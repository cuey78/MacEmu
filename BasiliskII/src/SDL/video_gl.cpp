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
#include <string>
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

/* Resolve a GL function pointer, preferring the ES variant where available
 * (macOS GL frameworks only expose the ES names for 3.x entry points). */
static void *gl_proc(const char *name)
{
	void *p = (void *)SDL_GL_GetProcAddress(name);
	if (!p) {
		std::string es = std::string("gl") + name + "ES2";
		p = (void *)SDL_GL_GetProcAddress(es.c_str());
	}
	return p;
}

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
static int gl_linear = 0;        /* filter override: 0 nearest, 1 linear */
static int gl_integer = 0;       /* 1 = integer scaling only */
static SDL_Window *gl_window = NULL;
static SDL_GLContext gl_context = NULL;

/* glBlitFramebuffer is core in GL 3.0 but not always exposed by the
 * legacy headers; resolve it like the rest of the 3.x entry points. */
typedef void (APIENTRYP PFNGLBLITFRAMEBUFFERPROC)(GLint, GLint, GLint, GLint,
												  GLint, GLint, GLint, GLint,
												  GLbitfield, GLenum);
static PFNGLBLITFRAMEBUFFERPROC glBlitFramebuffer_fn = NULL;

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
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
	gl_context = SDL_GL_CreateContext(gl_window);
	if (!gl_context) {
		printf("GL: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return 0;
	}
	if (!SDL_GL_MakeCurrent(gl_window, gl_context)) {
		printf("GL: SDL_GL_MakeCurrent failed: %s\n", SDL_GetError());
		SDL_GL_DestroyContext(gl_context);
		gl_context = NULL;
		return 0;
	}
	SDL_GL_SetSwapInterval(1);
	printf("GL renderer: %s\n", (const char *)glGetString(GL_RENDERER));

	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glGenFramebuffers(1, &fbo);
	/* No texture is attached yet, so the FBO is only checked for
	 * completeness once the guest-sized texture is attached in
	 * gl_video_present(). */
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	if (!tex || !fbo) {
		printf("GL: glGenTextures/glGenFramebuffers failed\n");
		if (fbo) glDeleteFramebuffers(1, &fbo);
		if (tex) glDeleteTextures(1, &tex);
		fbo = tex = 0;
		SDL_GL_MakeCurrent(gl_window, NULL);
		SDL_GL_DestroyContext(gl_context);
		gl_context = NULL;
		return 0;
	}

	glBlitFramebuffer_fn = (PFNGLBLITFRAMEBUFFERPROC)gl_proc("BlitFramebuffer");
	if (!glBlitFramebuffer_fn) {
		printf("GL: glBlitFramebuffer unavailable\n");
		glDeleteFramebuffers(1, &fbo);
		glDeleteTextures(1, &tex);
		fbo = tex = 0;
		SDL_GL_MakeCurrent(gl_window, NULL);
		SDL_GL_DestroyContext(gl_context);
		gl_context = NULL;
		return 0;
	}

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

void gl_video_set_filter(int linear) { gl_linear = linear ? 1 : 0; }
void gl_video_set_integer_scale(int on) { gl_integer = on ? 1 : 0; }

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

	/* Clamp the dirty rect to the guest frame so we never read past the
	 * end of a host-surface row or write outside the texture. */
	if (guest_w <= 0 || guest_h <= 0) return -1;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x >= guest_w || y >= guest_h || w <= 0 || h <= 0) return 0;
	if (w > guest_w - x) w = guest_w - x;
	if (h > guest_h - y) h = guest_h - y;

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

	/* Upload the dirty rect into the guest-sized texture. The host surface
	 * is ARGB8888 in memory (masks A=0xFF000000, R=0xFF0000, G=0xFF00,
	 * B=0xFF), and the texture is created with GL_BGRA +
	 * GL_UNSIGNED_INT_8_8_8_8_REV packing, which reads each 32-bit word as
	 * B,G,R,A bytes — so the words can be uploaded as-is, no conversion
	 * pass needed. GL_UNPACK_ROW_LENGTH lets us upload the dirty rect
	 * straight from the host surface, skipping the scratch copy. */
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h,
					GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
					static_cast<const uint8_t *>(pixels) +
						(size_t)y * pitch + (size_t)x * 4);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

	/* Aspect-fit the guest frame inside the window, centred. With integer
	 * scaling, snap the scale factor to an integer instead. */
	int rw = dw, rh = dh, rx = 0, ry = 0;
	if (guest_w > 0 && guest_h > 0 && dw > 0 && dh > 0) {
		double ar = (double)guest_w / (double)guest_h;
		if (gl_integer) {
			int s = dw / guest_w;
			if (dh / guest_h < s) s = dh / guest_h;
			if (s < 1) s = 1;
			rw = guest_w * s;
			rh = guest_h * s;
		}
		else if ((double)dw / (double)dh > ar) {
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
	glBlitFramebuffer_fn(0, 0, tex_w, tex_h,
					  rx, dh - ry, rx + rw, dh - ry - rh,
					  GL_COLOR_BUFFER_BIT,
					  gl_linear ? GL_LINEAR : GL_NEAREST);
	if (gl_window) SDL_GL_SwapWindow(gl_window);
	return 0;
}

void gl_video_shutdown(void)
{
	if (!gl_ready) return;
	/* GL resource deletion needs a current context. */
	if (gl_window && gl_context)
		SDL_GL_MakeCurrent(gl_window, gl_context);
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
