/*
 *  clip_sdl.cpp - Clipboard sharing (plain text) through SDL3
 *
 *  Mac text is Mac Roman with CR line endings; the host side is UTF-8.
 *  All functions are called from the emulation thread, which is SDL's main thread.
 */

#include "sysdeps.h"

#include <SDL.h>
#include <string>

#include "clip.h"
#include "cpu_emulation.h"
#include "emul_op.h"
#include "macos_util.h"
#include "main.h"
#include "prefs.h"

// Unicode code points for Mac Roman 0x80..0xff
static const uint16 mac_roman[128] = {
	0x00c4, 0x00c5, 0x00c7, 0x00c9, 0x00d1, 0x00d6, 0x00dc, 0x00e1,
	0x00e0, 0x00e2, 0x00e4, 0x00e3, 0x00e5, 0x00e7, 0x00e9, 0x00e8,
	0x00ea, 0x00eb, 0x00ed, 0x00ec, 0x00ee, 0x00ef, 0x00f1, 0x00f3,
	0x00f2, 0x00f4, 0x00f6, 0x00f5, 0x00fa, 0x00f9, 0x00fb, 0x00fc,
	0x2020, 0x00b0, 0x00a2, 0x00a3, 0x00a7, 0x2022, 0x00b6, 0x00df,
	0x00ae, 0x00a9, 0x2122, 0x00b4, 0x00a8, 0x2260, 0x00c6, 0x00d8,
	0x221e, 0x00b1, 0x2264, 0x2265, 0x00a5, 0x00b5, 0x2202, 0x2211,
	0x220f, 0x03c0, 0x222b, 0x00aa, 0x00ba, 0x03a9, 0x00e6, 0x00f8,
	0x00bf, 0x00a1, 0x00ac, 0x221a, 0x0192, 0x2248, 0x2206, 0x00ab,
	0x00bb, 0x2026, 0x00a0, 0x00c0, 0x00c3, 0x00d5, 0x0152, 0x0153,
	0x2013, 0x2014, 0x201c, 0x201d, 0x2018, 0x2019, 0x00f7, 0x25ca,
	0x00ff, 0x0178, 0x2044, 0x20ac, 0x2039, 0x203a, 0xfb01, 0xfb02,
	0x2021, 0x00b7, 0x201a, 0x201e, 0x2030, 0x00c2, 0x00ca, 0x00c1,
	0x00cb, 0x00c8, 0x00cd, 0x00ce, 0x00cf, 0x00cc, 0x00d3, 0x00d4,
	0xf8ff, 0x00d2, 0x00da, 0x00db, 0x00d9, 0x0131, 0x02c6, 0x02dc,
	0x00af, 0x02d8, 0x02d9, 0x02da, 0x00b8, 0x02dd, 0x02db, 0x02c7
};

// Classic TextEdit can't handle more than 32K
static const size_t MAX_PASTE = 32000;

static std::string last_text;		// Host text the Mac already has
static bool we_put_this_data = false;	// Set while we feed the Mac ourselves

static void append_utf8(std::string &s, uint32 c)
{
	if (c < 0x80)
		s += (char)c;
	else if (c < 0x800) {
		s += (char)(0xc0 | (c >> 6));
		s += (char)(0x80 | (c & 0x3f));
	} else {
		s += (char)(0xe0 | (c >> 12));
		s += (char)(0x80 | ((c >> 6) & 0x3f));
		s += (char)(0x80 | (c & 0x3f));
	}
}

static std::string mac_to_utf8(const uint8 *p, int32 length)
{
	std::string out;
	for (int32 i = 0; i < length; i++) {
		uint8 c = p[i];
		append_utf8(out, c == 13 ? 10 : c < 0x80 ? c : mac_roman[c - 0x80]);
	}
	return out;
}

static std::string utf8_to_mac(const char *s)
{
	std::string out;
	uint32 c;
	while ((c = SDL_StepUTF8(&s, NULL)) != 0 && out.size() < MAX_PASTE) {
		if (c == '\r' && *s == '\n')
			continue;		// CRLF -> CR
		if (c == '\n')
			out += '\r';
		else if (c < 0x80)
			out += (char)c;
		else {
			int i = 0;
			while (i < 128 && mac_roman[i] != c)
				i++;
			out += (char)(i < 128 ? 0x80 + i : '?');
		}
	}
	return out;
}

void ClipInit(void) {}
void ClipExit(void) {}
void ZeroScrap() {}

// The Mac has put something on its clipboard
void PutScrap(uint32 type, void *scrap, int32 length)
{
	if (we_put_this_data) {
		we_put_this_data = false;
		return;
	}
	if (type != FOURCC('T','E','X','T') || length <= 0 || PrefsFindBool("noclipconversion"))
		return;
	last_text = mac_to_utf8((const uint8 *)scrap, length);
	SDL_SetClipboardText(last_text.c_str());
}

// The Mac is about to read its clipboard: hand over new host text first
void GetScrap(void **handle, uint32 type, int32 offset)
{
	if (type != FOURCC('T','E','X','T') || !SDL_HasClipboardText())
		return;
	char *host = SDL_GetClipboardText();
	if (!host)
		return;
	std::string text = host;
	SDL_free(host);

	// Don't overwrite the Mac clipboard (which may also hold pictures
	// or styles) unless the host clipboard has actually changed
	if (text.empty() || text == last_text)
		return;
	const std::string mac = utf8_to_mac(text.c_str());

	M68kRegisters r;
	r.d[0] = mac.size();
	Execute68kTrap(0xa71e, &r);			// NewPtrSysClear()
	const uint32 scrap_area = r.a[0];
	if (!scrap_area)
		return;
	Host2Mac_memcpy(scrap_area, mac.data(), mac.size());

	// The code must be in Mac address space
	static const uint8 proc[] = {
		0x59, 0x8f,					// subq.l	#4,sp
		0xa9, 0xfc,					// ZeroScrap()
		0x2f, 0x3c, 0, 0, 0, 0,		// move.l	#length,-(sp)
		0x2f, 0x3c, 0, 0, 0, 0,		// move.l	#type,-(sp)
		0x2f, 0x3c, 0, 0, 0, 0,		// move.l	#outbuf,-(sp)
		0xa9, 0xfe,					// PutScrap()
		0x58, 0x8f,					// addq.l	#4,sp
		M68K_RTS >> 8, M68K_RTS & 0xff
	};
	r.d[0] = sizeof(proc);
	Execute68kTrap(0xa71e, &r);			// NewPtrSysClear()
	const uint32 proc_area = r.a[0];
	if (proc_area) {
		Host2Mac_memcpy(proc_area, proc, sizeof(proc));
		WriteMacInt32(proc_area +  6, mac.size());
		WriteMacInt32(proc_area + 12, type);
		WriteMacInt32(proc_area + 18, scrap_area);
		we_put_this_data = true;
		Execute68k(proc_area, &r);
		we_put_this_data = false;
		last_text = text;
		r.a[0] = proc_area;
		Execute68kTrap(0xa01f, &r);		// DisposePtr()
	}
	r.a[0] = scrap_area;
	Execute68kTrap(0xa01f, &r);			// DisposePtr()
}
