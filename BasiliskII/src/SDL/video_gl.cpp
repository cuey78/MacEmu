/*
 *  video_gl.cpp - OpenGL render backend (hardware blit scaling)
 *
 *  Basilisk II (C) 1997-2008 Christian Bauer
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 *  Design notes
 *  ------------
 *  No shaders and no FSR pass: the guest frame is uploaded to a guest-sized
 *  texture, attached to an FBO, and blitted to the default framebuffer with
 *  glBlitFramebuffer, which scales it to the window (nearest or linear per
 *  window_scale).  This is the same structure as the standalone sdl_renderer
 *  demo, adapted to our init/available/set_size/present/shutdown API and the
 *  dirty-rect upload.
 */

#include "config.h"

#include <SDL.h>
#include <cstdio>
#include <cstring>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

#ifdef __APPLE__
#include <OpenGL/gl3.h>
#include <OpenGL/gl3ext.h>
#else
#include <GL/glcorearb.h>
#endif

#include "video_gl.h"

#ifdef ENABLE_OPENGL

/* ------------------------------------------------------------------------
 *  GL object handles
 * ---------------------------------------------------------------------- */
static bool gl_ready = false;
static GLuint tex = 0;          /* guest frame, guest-sized */
static GLuint fbo = 0;          /* FBO attaching tex for blit-read */
static int guest_w = 0, guest_h = 0;
static int win_w = 0, win_h = 0;
static int tex_w = 0, tex_h = 0;   /* current allocated texture dims */
static int scale = 1;            /* 1 = nearest, 2+ = linear upscale */
static SDL_Window *gl_window = NULL;
static SDL_GLContext gl_context = NULL;

/* ------------------------------------------------------------------------
 *  Public API
 * ---------------------------------------------------------------------- */

int gl_video_init(void *sdl_window)
{
	if (!sdl_window) return 0;
	gl_window = (SDL_Window *)sdl_window;

	/* 3.3 compat context: FBO + glBlitFramebuffer need no extensions, and
	 * compat keeps the legacy calls (glBegin etc.) working for debugging. */
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	gl_context = SDL_GL_CreateContext(gl_window);
	if (!gl_context) {
		printf("GL: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return 0;
	}
	SDL_GL_MakeCurrent(gl_window, gl_context);
	SDL_GL_SetSwapInterval(1);
	printf("GL renderer: %s\n", (const char *)glGetString(GL_RENDERER));

	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glGenFramebuffers(1, &fbo);

	gl_ready = true;
	return 1;
}

int gl_video_available(void)
{
	return gl_ready ? 1 : 0;
}

void gl_video_set_size(int gw, int gh, int ww, int wh)
{
	guest_w = gw;
	guest_h = gh;
	win_w = ww;
	win_h = wh;

	/* Derive the upscale factor from the window/guest ratio. */
	if (guest_w > 0 && guest_h > 0) {
		int s = ww / guest_w;
		scale = (s >= 2) ? s : 1;
	}
}

int gl_video_present(const void *pixels, int pitch, int x, int y, int w, int h)
{
	if (!gl_ready || !pixels) return -1;

	/* Ensure our GL context is current. */
	if (gl_window && gl_context)
		SDL_GL_MakeCurrent(gl_window, gl_context);

	/* Use actual drawable size (handles Wayland/HiDPI and resizes). */
	int dw = win_w, dh = win_h;
	if (gl_window) SDL_GetWindowSizeInPixels(gl_window, &dw, &dh);
	if (dw <= 0) dw = win_w;
	if (dh <= 0) dh = win_h;

	/* (Re)allocate the texture and attach it to the FBO when the guest
	 * size changes.  glTexSubImage2D needs existing storage, so allocate
	 * with a null upload first. */
	if (guest_w > 0 && guest_h > 0 && (guest_w != tex_w || guest_h != tex_h)) {
		glBindTexture(GL_TEXTURE_2D, tex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, guest_w, guest_h, 0,
					 GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, NULL);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
								GL_TEXTURE_2D, tex, 0);
		tex_w = guest_w;
		tex_h = guest_h;
		printf("GL: alloc tex=%u fbo=%u err=0x%x status=0x%x\n",
			   tex, fbo, glGetError(), glCheckFramebufferStatus(GL_FRAMEBUFFER));
	}

	/* Upload the dirty rect into the guest-sized texture. The host surface is
	 * ABGR in memory (masks R=0xFF0000,G=0xFF00,B=0xFF at 32bpp), so convert
	 * each pixel to a packed ABGR word and upload with GL_BGRA packing: the
	 * bytes then land in the texture as R,G,B,A. */
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glBindTexture(GL_TEXTURE_2D, tex);
	static uint32_t *scratch = NULL;
	static int scratch_w = 0, scratch_h = 0;
	if (w > scratch_w || h > scratch_h) {
		delete[] scratch;
		scratch_w = w > scratch_w ? w : scratch_w;
		scratch_h = h > scratch_h ? h : scratch_h;
		scratch = new uint32_t[scratch_w * scratch_h];
	}
	const uint32_t *base = static_cast<const uint32_t *>(pixels);
	for (int row = 0; row < h; row++) {
		const uint32_t *srow = base + (y + row) * (pitch / 4) + x;
		for (int col = 0; col < w; col++) {
			uint32_t p = srow[col];
			scratch[row * w + col] = (p & 0xFF000000u) | (p & 0xFF0000u) | (p & 0xFF00u) | (p & 0xFFu);
		}
	}
	glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h,
					GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, scratch);

	/* Aspect-fit the guest frame inside the window, centred. */
	int rw = dw, rh = dh, rx = 0, ry = 0;
	if (guest_w > 0 && guest_h > 0 && dw > 0 && dh > 0) {
		double ar = (double)guest_w / (double)guest_h;
		if ((double)dw / (double)dh > ar) {
			rh = dh;
			rw = (int)(dh * ar);
		} else {
			rw = dw;
			rh = (int)(dw / ar);
		}
		rx = (dw - rw) / 2;
		ry = (dh - rh) / 2;
	}

	/* Blit guest texture -> window. Destination Y is flipped: SDL rows run
	 * top-down, GL bottom-up. */
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
	glViewport(0, 0, dw, dh);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
	glBlitFramebuffer(0, 0, tex_w, tex_h,
					  rx, dh - ry, rx + rw, dh - ry - rh,
					  GL_COLOR_BUFFER_BIT,
					  scale > 1 ? GL_LINEAR : GL_NEAREST);
	if (gl_window) SDL_GL_SwapWindow(gl_window);
	return 0;
}

void gl_video_shutdown(void)
{
	if (!gl_ready) return;
	if (fbo) glDeleteFramebuffers(1, &fbo);
	if (tex) glDeleteTextures(1, &tex);
	if (gl_context) {
		SDL_GL_MakeCurrent(gl_window, NULL);
		SDL_GL_DestroyContext(gl_context);
		gl_context = NULL;
	}
	gl_window = NULL;
	gl_ready = false;
	tex = fbo = 0;
	tex_w = tex_h = 0;
}

#else /* !ENABLE_OPENGL */

int gl_video_init(void *) { return 0; }
int gl_video_available(void) { return 0; }
void gl_video_set_size(int, int, int, int) {}
int gl_video_present(const void *, int, int, int, int, int) { return -1; }
void gl_video_shutdown(void) {}

#endif /* ENABLE_OPENGL */
