/*
 *  video_vk.h - Vulkan render backend (hardware blit scaling)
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
 */

#ifndef VIDEO_VK_H
#define VIDEO_VK_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  vk_video_init
 *    Create a Vulkan instance/device/surface on the given SDL window and
 *    build the swapchain.  Returns 1 on success, 0 on failure (caller
 *    should fall back to the SDL_Renderer path).  Must be called after the
 *    window exists and before any vk_video_present() call.
 */
int vk_video_init(void *sdl_window);

/*
 *  vk_video_available
 *    Returns 1 if the Vulkan backend was successfully initialised.
 */
int vk_video_available(void);

/*
 *  vk_video_set_size
 *    Inform the backend of the guest (internal) resolution and the current
 *    window size.  Called whenever the video mode or window changes.
 */
void vk_video_set_size(int guest_w, int guest_h, int win_w, int win_h);

/*
 *  vk_video_present
 *    Copy the host surface pixels (RGBA/ABGR 32-bit, given by pitch) for
 *    the dirty rect from a staging buffer into the guest-sized image, then
 *    vkCmdBlitImage it to the swapchain image, scaled to the window
 *    (nearest at scale 1, linear when upscaled).  Returns 0 on success,
 *    -1 on error.
 *
 *    pixels:  pointer to the top-left of the dirty rect within host_surface
 *    pitch:   bytes per row of host_surface
 *    rect:    dirty rect in guest-pixel coordinates (x,y,w,h)
 */
int vk_video_present(const void *pixels, int pitch, int x, int y, int w, int h);

/*
 *  vk_video_set_filter
 *    Set the blit filter: 0 = nearest, 1 = linear.  Default is nearest;
 *    the SDL layer picks linear for fractional window scales.
 */
void vk_video_set_filter(int linear);

/*
 *  vk_video_set_integer_scale
 *    When 1, the guest frame is scaled by an integer factor only (letterbox
 *    bars instead of fractional stretch).  Default 0 (aspect-fit).
 */
void vk_video_set_integer_scale(int on);

/*
 *  vk_video_shutdown
 *    Destroy all Vulkan resources.
 */
void vk_video_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* VIDEO_VK_H */