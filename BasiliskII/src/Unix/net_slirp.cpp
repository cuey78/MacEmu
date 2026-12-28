/*
 *  net_slirp.cpp - User-mode networking through the system libslirp
 *
 *  libslirp is not thread safe: after net_slirp_start() only its own thread
 *  calls into it. Frames cross threads on datagram sockets, which keep
 *  packet boundaries.
 */

#include <libslirp.h>	// from pkg-config; not the old copy in src/slirp/

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "net_slirp.h"

static Slirp *slirp = NULL;
static int to_mac[2] = { -1, -1 };		// [0] read by emulator, [1] written by us
static int from_mac[2] = { -1, -1 };	// [0] read by us, [1] written by emulator
static pthread_t thread;
static bool thread_active = false;

typedef std::vector<struct pollfd> poll_list;

static ssize_t send_packet(const void *buf, size_t len, void *)
{
	// Never block: a full queue drops the frame, like a real network
	send(to_mac[1], buf, len, MSG_DONTWAIT);
	return len;
}

static void guest_error(const char *msg, void *)
{
	fprintf(stderr, "slirp: %s\n", msg);
}

static int64_t clock_get_ns(void *)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// Timers are only used for IPv6 router advertisements, which are disabled
static void *timer_new(SlirpTimerCb, void *, void *) { static int dummy; return &dummy; }
static void timer_free(void *, void *) {}
static void timer_mod(void *, int64_t, void *) {}
static void poll_fd_changed(int, void *) {}
static void notify(void *) {}

static int add_poll(int fd, int events, void *opaque)
{
	poll_list *list = (poll_list *)opaque;
	struct pollfd p = { fd, 0, 0 };
	if (events & SLIRP_POLL_IN)  p.events |= POLLIN;
	if (events & SLIRP_POLL_OUT) p.events |= POLLOUT;
	if (events & SLIRP_POLL_PRI) p.events |= POLLPRI;
	list->push_back(p);
	return list->size() - 1;
}

static int get_revents(int idx, void *opaque)
{
	const short r = (*(poll_list *)opaque)[idx].revents;
	int events = 0;
	if (r & POLLIN)  events |= SLIRP_POLL_IN;
	if (r & POLLOUT) events |= SLIRP_POLL_OUT;
	if (r & POLLPRI) events |= SLIRP_POLL_PRI;
	if (r & POLLERR) events |= SLIRP_POLL_ERR;
	if (r & POLLHUP) events |= SLIRP_POLL_HUP;
	return events;
}

/*
 *  Some libslirp builds (seen with Ubuntu's 4.7.0) crash in ip_reass() when a
 *  datagram's later fragment arrives first. Drop such fragments: IP may lose
 *  packets, and in-order fragments pass untouched.
 */
static bool safe_frame(const uint8_t *f, ssize_t len)
{
	struct first_fragment { uint8_t key[11]; int64_t seen; };
	static first_fragment table[16];
	static int next = 0;

	if (len < 34 || f[12] != 0x08 || f[13] != 0x00)
		return true;				// Not IPv4
	const uint8_t *ip = f + 14;
	const bool more = ip[6] & 0x20;
	const int offset = ((ip[6] & 0x1f) << 8) | ip[7];
	if (!more && offset == 0)
		return true;				// Not a fragment

	uint8_t key[11];
	memcpy(key, ip + 12, 8);		// Source and destination address
	memcpy(key + 8, ip + 4, 2);		// Identification
	key[10] = ip[9];				// Protocol
	const int64_t now = clock_get_ns(NULL);

	if (offset == 0) {
		memcpy(table[next].key, key, sizeof(key));
		table[next].seen = now;
		next = (next + 1) % 16;
		return true;
	}
	for (int i = 0; i < 16; i++) {
		// Expire well before libslirp discards its own queue
		if (table[i].seen && now - table[i].seen < 5000000000LL && !memcmp(table[i].key, key, sizeof(key))) {
			if (!more)
				table[i].seen = 0;	// Datagram done: a duplicate must not restart it
			return true;
		}
	}
	return false;
}

static void *slirp_thread(void *)
{
	poll_list fds;
	uint8_t frame[2048];

	for (;;) {
		fds.clear();
		add_poll(from_mac[0], SLIRP_POLL_IN, &fds);
		uint32_t timeout = 1000;	// ms; libslirp lowers it as needed
		slirp_pollfds_fill(slirp, &timeout, add_poll, &fds);

		int res = poll(&fds[0], fds.size(), timeout);
		if (res < 0 && errno != EINTR)
			break;
		slirp_pollfds_poll(slirp, res < 0, get_revents, &fds);

		if (res > 0 && (fds[0].revents & POLLIN)) {
			ssize_t len = recv(from_mac[0], frame, sizeof(frame), MSG_DONTWAIT);
			if (len == 0)
				break;				// Empty datagram: quit
			if (len > 0 && safe_frame(frame, len))
				slirp_input(slirp, frame, len);
		}
	}
	return NULL;
}

int net_slirp_init(void)
{
	static const SlirpCb callbacks = [] {
		SlirpCb cb;
		memset(&cb, 0, sizeof(cb));
		cb.send_packet = send_packet;
		cb.guest_error = guest_error;
		cb.clock_get_ns = clock_get_ns;
		cb.timer_new = timer_new;
		cb.timer_free = timer_free;
		cb.timer_mod = timer_mod;
		cb.register_poll_fd = poll_fd_changed;
		cb.unregister_poll_fd = poll_fd_changed;
		cb.notify = notify;
		return cb;
	}();

	SlirpConfig cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.version = 1;
	cfg.in_enabled = true;
	inet_aton("10.0.2.0", &cfg.vnetwork);
	inet_aton("255.255.255.0", &cfg.vnetmask);
	inet_aton(NET_SLIRP_HOST_ADDR, &cfg.vhost);
	inet_aton(NET_SLIRP_GUEST_ADDR, &cfg.vdhcp_start);
	inet_aton(NET_SLIRP_DNS_ADDR, &cfg.vnameserver);

	if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, to_mac) < 0 ||
	    socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, from_mac) < 0 ||
	    (slirp = slirp_new(&cfg, &callbacks, NULL)) == NULL) {
		int fd = to_mac[0];
		net_slirp_exit();
		if (fd >= 0)
			close(fd);
		return -1;
	}
	return to_mac[0];
}

bool net_slirp_redir(bool udp, int host_port, struct in_addr guest_addr, int guest_port)
{
	struct in_addr any;
	any.s_addr = htonl(INADDR_ANY);
	return slirp && slirp_add_hostfwd(slirp, udp, any, host_port, guest_addr, guest_port) == 0;
}

bool net_slirp_start(void)
{
	thread_active = slirp && pthread_create(&thread, NULL, slirp_thread, NULL) == 0;
	return thread_active;
}

void net_slirp_send(const void *frame, int len)
{
	if (thread_active && len > 0)
		send(from_mac[1], frame, len, MSG_DONTWAIT);
}

void net_slirp_exit(void)
{
	if (thread_active) {
		while (send(from_mac[1], "", 0, 0) < 0 && errno == EINTR) ;
		pthread_join(thread, NULL);
		thread_active = false;
	}
	if (slirp) {
		slirp_cleanup(slirp);
		slirp = NULL;
	}
	if (to_mac[1] >= 0) close(to_mac[1]);
	if (from_mac[0] >= 0) close(from_mac[0]);
	if (from_mac[1] >= 0) close(from_mac[1]);
	to_mac[0] = to_mac[1] = from_mac[0] = from_mac[1] = -1;
}
