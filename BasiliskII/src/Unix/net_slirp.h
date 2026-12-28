/*
 *  net_slirp.h - User-mode networking through the system libslirp
 */

#ifndef NET_SLIRP_H
#define NET_SLIRP_H

#include <netinet/in.h>

// Virtual network seen by the Mac
#define NET_SLIRP_GUEST_ADDR "10.0.2.15"	// Also handed out by DHCP
#define NET_SLIRP_HOST_ADDR  "10.0.2.2"		// Gateway, i.e. the host
#define NET_SLIRP_DNS_ADDR   "10.0.2.3"

// Create the network. Returns a datagram socket that yields one Ethernet
// frame for the Mac per read(), or -1 on failure.
extern int net_slirp_init(void);
// Forward a host port to the Mac. Call between init and start.
extern bool net_slirp_redir(bool udp, int host_port, struct in_addr guest_addr, int guest_port);
extern bool net_slirp_start(void);
extern void net_slirp_send(const void *frame, int len);	// Mac -> network
extern void net_slirp_exit(void);	// Stops the thread and frees everything but the returned socket

#endif
