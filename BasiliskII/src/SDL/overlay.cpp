/*
 *  overlay.cpp - On-screen menu: floppy drives and power
 */

#include "sysdeps.h"

#include <SDL.h>
#include <string>
#include <vector>

#include "overlay.h"
#include "sony.h"

enum { BTN_INSERT0 = 1, BTN_INSERT1, BTN_EJECT0, BTN_EJECT1, BTN_RESET, BTN_OFF, BTN_CLOSE };

static const int DRIVES = 2;
static const int ROW = 16;					// Row height
static const int BAR_H = 4 * ROW + 4;		// Drive 0, Drive 1, power, message
static const Uint64 CONFIRM_MS = 4000;

struct button { SDL_FRect r; int id; };

static bool visible = false;
static bool dirty = false;
static SDL_Window *window = NULL;
static SDL_Surface *bar = NULL, *composed = NULL;
static std::vector<button> buttons;
static int scale = 1;						// 2 on large Mac screens
static std::string message, shown[DRIVES];
static int armed = 0;						// Button waiting for a second click
static Uint64 armed_at = 0;
static bool swallow_up = false;				// Release of a click on the menu
static overlay_action action = OVERLAY_NONE;

// The file dialog may call back on another thread
static SDL_AtomicInt dialog_done;
static std::string dialog_path, dialog_error;
static int dialog_drive = 0;

static void SDLCALL dialog_callback(void *, const char * const *files, int)
{
	dialog_path = files && files[0] ? files[0] : "";
	dialog_error = files ? "" : "No file dialog. Drop a file here instead";
	SDL_SetAtomicInt(&dialog_done, 1);
}

static void insert(int drive, const std::string &path)
{
	const char *error = SonyInsert(drive, path.c_str());
	message = error ? error : "";
	dirty = true;
}

void OverlayShow(bool show, SDL_Window *w, bool hardware_cursor)
{
	visible = show;
	window = w;
	armed = 0;
	message.clear();
	dirty = true;
	if (show) {
		// Refresh the drive labels from the current drive state
		for (int i = 0; i < DRIVES; i++) {
			std::string path;
			if (!SonyGetDrive(i, path))
				path.clear();
			shown[i] = path;
		}
	}
	else {
		buttons.clear();
		if (!hardware_cursor)
			SDL_HideCursor();
	}
}

bool OverlayVisible(void)
{
	return visible;
}

static int button_at(int x, int y)
{
	const float fx = (float)x / scale, fy = (float)y / scale;
	for (size_t i = 0; i < buttons.size(); i++) {
		const SDL_FRect &r = buttons[i].r;
		if (fx >= r.x && fx < r.x + r.w && fy >= r.y && fy < r.y + r.h)
			return buttons[i].id;
	}
	return 0;
}

static void press(int id)
{
	const bool confirmed = armed == id && SDL_GetTicks() - armed_at < CONFIRM_MS;
	armed = 0;
	message.clear();
	dirty = true;

	switch (id) {
	case BTN_INSERT0:
	case BTN_INSERT1: {
		static const SDL_DialogFileFilter filters[] = {
			{ "Floppy images", "img;dsk;image;hfv;dc42;flp" },
			{ "All files", "*" }
		};
		dialog_drive = id - BTN_INSERT0;
		SDL_ShowOpenFileDialog(dialog_callback, NULL, window, filters, 2, NULL, false);
		break;
	}
	case BTN_EJECT0:
	case BTN_EJECT1:
		if (confirmed)
			SonyForceEject(id - BTN_EJECT0);
		else {
			armed = id;
			message = "Better: drag to Trash in the Mac";
		}
		break;
	case BTN_RESET:
	case BTN_OFF:
		if (confirmed)
			action = id == BTN_RESET ? OVERLAY_HARD_RESET : OVERLAY_POWER_OFF;
		else {
			armed = id;
			message = "Unsaved Mac data will be lost";
		}
		break;
	case BTN_CLOSE:
		visible = false;
		buttons.clear();
		break;
	}
	if (armed)
		armed_at = SDL_GetTicks();
}

bool OverlayEvent(const SDL_Event &event, int x, int y, bool hardware_cursor)
{
	if (event.type == SDL_EVENT_DROP_FILE) {
		// Onto a drive's row, or else into the first empty drive
		int drive = visible && y / scale < DRIVES * ROW ? y / scale / ROW : -1;
		std::string path;
		for (int i = 0; drive < 0 && i < DRIVES; i++)
			if (!SonyGetDrive(i, path))
				drive = i;
		if (drive < 0)
			message = "Both drives are full";
		else if (event.drop.data)
			insert(drive, event.drop.data);
		dirty = true;
		return true;
	}

	if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && swallow_up) {
		swallow_up = false;
		return true;
	}
	if (!visible)
		return false;

	const bool over_bar = y < BAR_H * scale;
	switch (event.type) {
	case SDL_EVENT_MOUSE_MOTION:
		// The Mac's own cursor is hidden under the bar, so show the host's
		if (over_bar)
			SDL_ShowCursor();
		else if (!hardware_cursor)
			SDL_HideCursor();
		return false;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		if (!over_bar)
			return false;
		swallow_up = true;
		if (event.button.button == SDL_BUTTON_LEFT) {
			press(button_at(x, y));
			if (!visible && !hardware_cursor)
				SDL_HideCursor();
		}
		return true;
	case SDL_EVENT_KEY_DOWN:
		if (event.key.scancode == SDL_SCANCODE_ESCAPE && !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
			OverlayShow(false, window, hardware_cursor);
			return true;
		}
		return false;
	default:
		return false;
	}
}

bool OverlayPoll(void)
{
	if (SDL_GetAtomicInt(&dialog_done)) {
		SDL_SetAtomicInt(&dialog_done, 0);
		if (!dialog_path.empty())
			insert(dialog_drive, dialog_path);
		else if (!dialog_error.empty()) {
			message = dialog_error;
			dirty = true;
		}
	}
	if (visible) {
		// The Mac can eject disks while the menu is open
		for (int i = 0; i < DRIVES; i++) {
			std::string path;
			if (!SonyGetDrive(i, path))
				path.clear();
			if (path != shown[i]) {
				shown[i] = path;
				dirty = true;
			}
		}
		if (armed && SDL_GetTicks() - armed_at >= CONFIRM_MS) {
			armed = 0;
			message.clear();
			dirty = true;
		}
	}
	const bool repaint = dirty;
	dirty = false;
	return repaint;
}

overlay_action OverlayTakeAction(void)
{
	const overlay_action a = action;
	action = OVERLAY_NONE;
	return a;
}

static void draw_button(SDL_Renderer *r, float x, float y, const char *label, int id)
{
	button b = { { x, y, (float)(SDL_strlen(label) * 8 + 8), ROW - 2 }, id };
	if (armed == id)
		SDL_SetRenderDrawColor(r, 170, 40, 40, 255);
	else
		SDL_SetRenderDrawColor(r, 75, 75, 85, 255);
	SDL_RenderFillRect(r, &b.r);
	SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
	SDL_RenderDebugText(r, x + 4, y + 3, label);
	buttons.push_back(b);
}

static void draw_bar(int width)
{
	scale = width >= 1280 ? 2 : 1;
	const float w = (float)width / scale;
	if (!bar || bar->w != width || bar->h != BAR_H * scale) {
		SDL_DestroySurface(bar);
		bar = SDL_CreateSurface(width, BAR_H * scale, SDL_PIXELFORMAT_ARGB8888);
	}
	SDL_Renderer *r = bar ? SDL_CreateSoftwareRenderer(bar) : NULL;
	if (!r)
		return;
	SDL_SetRenderScale(r, scale, scale);
	SDL_SetRenderDrawColor(r, 35, 35, 42, 255);
	SDL_RenderClear(r);
	buttons.clear();

	for (int i = 0; i < DRIVES; i++) {
		std::string path;
		const bool full = SonyGetDrive(i, path);
		std::string name = full ? path.substr(path.find_last_of('/') + 1) : "empty";
		const size_t room = (size_t)(w - 90) / 8 - 9;
		if (name.size() > room)
			name = name.substr(0, room - 2) + "..";
		for (size_t c = 0; c < name.size(); c++)	// The font is ASCII only
			if ((unsigned char)name[c] > 126)
				name[c] = '?';
		const float y = 2 + i * ROW;
		SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
		SDL_RenderDebugTextFormat(r, 6, y + 3, "Drive %d: %s", i, name.c_str());
		if (full)
			draw_button(r, w - 78, y, armed == BTN_EJECT0 + i ? "Sure?" : "Eject", BTN_EJECT0 + i);
		else
			draw_button(r, w - 78, y, "Insert", BTN_INSERT0 + i);
	}
	const float y = 2 + DRIVES * ROW;
	draw_button(r, 6, y, armed == BTN_RESET ? "Confirm reset" : "Hard Reset", BTN_RESET);
	draw_button(r, 130, y, armed == BTN_OFF ? "Confirm off" : "Power Off", BTN_OFF);
	draw_button(r, w - 54, y, "Close", BTN_CLOSE);
	SDL_SetRenderDrawColor(r, 255, 210, 90, 255);
	SDL_RenderDebugText(r, 6, y + ROW + 3, message.c_str());

	SDL_RenderPresent(r);
	SDL_DestroyRenderer(r);
}

SDL_Surface *OverlayCompose(SDL_Surface *frame)
{
	if (!visible || !frame)
		return frame;
	if (!composed || composed->w != frame->w || composed->h != frame->h || composed->format != frame->format) {
		SDL_DestroySurface(composed);
		composed = SDL_CreateSurface(frame->w, frame->h, frame->format);
		if (!composed)
			return frame;
	}
	SDL_SetSurfaceBlendMode(frame, SDL_BLENDMODE_NONE);
	SDL_BlitSurface(frame, NULL, composed, NULL);
	draw_bar(frame->w);
	if (bar) {
		SDL_SetSurfaceBlendMode(bar, SDL_BLENDMODE_NONE);
		SDL_BlitSurface(bar, NULL, composed, NULL);
	}
	return composed;
}
