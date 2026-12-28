/*
 *  overlay.h - On-screen menu: floppy drives and power
 *
 *  All functions are called from the emulation thread.
 */

#ifndef OVERLAY_H
#define OVERLAY_H

#include <SDL.h>

enum overlay_action { OVERLAY_NONE, OVERLAY_HARD_RESET, OVERLAY_POWER_OFF };

extern void OverlayShow(bool show, SDL_Window *window, bool hardware_cursor);
extern bool OverlayVisible(void);
// x/y are Mac screen coordinates. Returns true if the Mac must not see the event.
extern bool OverlayEvent(const SDL_Event &event, int x, int y, bool hardware_cursor);
extern bool OverlayPoll(void);				// True if the screen needs repainting
extern overlay_action OverlayTakeAction(void);
extern SDL_Surface *OverlayCompose(SDL_Surface *frame);	// Returns frame when hidden

#endif
