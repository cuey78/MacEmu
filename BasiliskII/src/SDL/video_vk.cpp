/*
 *  video_vk.cpp - Vulkan render backend (hardware blit scaling)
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
 *  No shaders and no FSR pass: the guest frame is copied from a host-visible
 *  staging buffer into a guest-sized image, then vkCmdBlitImage scales it to
 *  the swapchain image (nearest or linear per window_scale).  This is the
 *  same structure as the standalone sdl_renderer demo, adapted to our
 *  init/available/set_size/present/shutdown API and the dirty-rect upload.
 *  Single frame in flight keeps the synchronisation simple.
 */

#include <config.h>

#include <SDL.h>
#include <SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "video_vk.h"

/* ------------------------------------------------------------------------ */
/*  Backend state                                                            */
/* ------------------------------------------------------------------------ */

static VkInstance          g_instance     = VK_NULL_HANDLE;
static VkPhysicalDevice   g_phys         = VK_NULL_HANDLE;
static VkDevice           g_device       = VK_NULL_HANDLE;
static VkQueue            g_queue        = VK_NULL_HANDLE;
static uint32_t           g_queue_family = 0;
static VkSurfaceKHR       g_surface      = VK_NULL_HANDLE;
static VkSwapchainKHR     g_swapchain    = VK_NULL_HANDLE;
static std::vector<VkImage> g_images;
static VkFormat           g_format       = VK_FORMAT_UNDEFINED;
static VkExtent2D         g_extent       = {0, 0};
static uint32_t           g_frame_count  = 0;
static VkSemaphore        g_acquired     = VK_NULL_HANDLE;
static std::vector<VkSemaphore> g_rendered;   /* one per swapchain image */
static VkFence            g_fence        = VK_NULL_HANDLE;
static VkCommandPool      g_cmd_pool     = VK_NULL_HANDLE;
static VkCommandBuffer    g_cmd          = VK_NULL_HANDLE;

/* Staging buffer (host-visible) holding one frame of guest pixels. */
static VkBuffer        g_staging     = VK_NULL_HANDLE;
static VkDeviceMemory  g_staging_mem = VK_NULL_HANDLE;
static void           *g_staging_map = NULL;
static VkDeviceSize    g_staging_sz  = 0;

/* Guest-sized source image that the blit scales from. */
static VkImage         g_src_image   = VK_NULL_HANDLE;
static VkImageView     g_src_view    = VK_NULL_HANDLE;
static VkDeviceMemory  g_src_mem     = VK_NULL_HANDLE;
static int             g_src_w = 0, g_src_h = 0;

static int  g_guest_w = 0, g_guest_h = 0;
static int  g_win_w   = 0, g_win_h   = 0;
static int  g_ready   = 0;
static int  g_scale   = 1;
static int  g_linear  = 0;       /* filter override: 0 nearest, 1 linear */
static int  g_integer = 0;       /* 1 = integer scaling only */
static bool g_swap_dirty = false;

/* ------------------------------------------------------------------------ */
/*  Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static void vk_check(VkResult r, const char *what) {
	if (r != VK_SUCCESS)
		fprintf(stderr, "Vulkan: %s failed (%d)\n", what, (int)r);
}

static uint32_t find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags props) {
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(g_phys, &mp);
	for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
		if ((type_bits & (1u << i)) &&
			(mp.memoryTypes[i].propertyFlags & props) == props)
			return i;
	}
	return ~0u;
}

/* Create a host-visible staging buffer of the given size, mapped for memcpy. */
static VkResult create_staging(VkDeviceSize size) {
	if (g_staging) {
		vkDestroyBuffer(g_device, g_staging, nullptr);
		vkFreeMemory(g_device, g_staging_mem, nullptr);
		g_staging = VK_NULL_HANDLE;
		g_staging_mem = VK_NULL_HANDLE;
		g_staging_map = NULL;
	}
	VkBufferCreateInfo bci = {};
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = size;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VkResult r = vkCreateBuffer(g_device, &bci, nullptr, &g_staging);
	if (r != VK_SUCCESS) return r;
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(g_device, g_staging, &req);
	VkMemoryAllocateInfo ai = {};
	ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	ai.allocationSize = req.size;
	ai.memoryTypeIndex = find_memory_type(req.memoryTypeBits,
						VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
						VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	r = vkAllocateMemory(g_device, &ai, nullptr, &g_staging_mem);
	if (r != VK_SUCCESS) { vkDestroyBuffer(g_device, g_staging, nullptr); return r; }
	vkBindBufferMemory(g_device, g_staging, g_staging_mem, 0);
	r = vkMapMemory(g_device, g_staging_mem, 0, size, 0, &g_staging_map);
	if (r != VK_SUCCESS) {
		vkDestroyBuffer(g_device, g_staging, nullptr);
		vkFreeMemory(g_device, g_staging_mem, nullptr);
		g_staging = VK_NULL_HANDLE;
		g_staging_mem = VK_NULL_HANDLE;
		return r;
	}
	g_staging_sz = size;
	return VK_SUCCESS;
}

/* Create the guest-sized source image (BGRA, transfer dst + blit src). */
static VkResult create_src_image(int w, int h) {
	if (g_src_image) {
		vkDestroyImageView(g_device, g_src_view, nullptr);
		vkDestroyImage(g_device, g_src_image, nullptr);
		vkFreeMemory(g_device, g_src_mem, nullptr);
		g_src_view = VK_NULL_HANDLE;
		g_src_image = VK_NULL_HANDLE;
		g_src_mem = VK_NULL_HANDLE;
		g_src_w = g_src_h = 0;
	}
	VkImageCreateInfo ci = {};
	ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_B8G8R8A8_UNORM;
	ci.extent = { (uint32_t)w, (uint32_t)h, 1 };
	ci.mipLevels = 1;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	VkResult r = vkCreateImage(g_device, &ci, nullptr, &g_src_image);
	if (r != VK_SUCCESS) return r;
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(g_device, g_src_image, &req);
	VkMemoryAllocateInfo ai = {};
	ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	ai.allocationSize = req.size;
	ai.memoryTypeIndex = find_memory_type(req.memoryTypeBits,
						VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	r = vkAllocateMemory(g_device, &ai, nullptr, &g_src_mem);
	if (r != VK_SUCCESS) { vkDestroyImage(g_device, g_src_image, nullptr); return r; }
	vkBindImageMemory(g_device, g_src_image, g_src_mem, 0);
	VkImageViewCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	vi.image = g_src_image;
	vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vi.format = VK_FORMAT_B8G8R8A8_UNORM;
	vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	r = vkCreateImageView(g_device, &vi, nullptr, &g_src_view);
	if (r != VK_SUCCESS) {
		vkDestroyImage(g_device, g_src_image, nullptr);
		vkFreeMemory(g_device, g_src_mem, nullptr);
		g_src_image = VK_NULL_HANDLE;
		g_src_mem = VK_NULL_HANDLE;
		return r;
	}
	g_src_w = w;
	g_src_h = h;
	return VK_SUCCESS;
}

static void barrier(VkCommandBuffer cb, VkImage img,
					VkAccessFlags src, VkPipelineStageFlags src_stage,
					VkPipelineStageFlags dst_stage, VkAccessFlags dst,
					VkImageLayout old_layout, VkImageLayout new_layout) {
	VkImageMemoryBarrier b = {};
	b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	b.srcAccessMask = src;
	b.dstAccessMask = dst;
	b.oldLayout = old_layout;
	b.newLayout = new_layout;
	b.image = img;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, nullptr,
						0, nullptr, 1, &b);
}

/* (Re)create the swapchain at the current window size. */
static bool create_swapchain() {
	vkDeviceWaitIdle(g_device);
	VkSurfaceCapabilitiesKHR cap;
	if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &cap) != VK_SUCCESS)
		return false;
	VkExtent2D e = cap.currentExtent;
	if (e.width == 0xFFFFFFFFu) {   /* Wayland: we choose the size */
		e.width  = g_win_w ? g_win_w : 640;
		e.height = g_win_h ? g_win_h : 480;
		if (e.width  < cap.minImageExtent.width)  e.width  = cap.minImageExtent.width;
		if (e.width  > cap.maxImageExtent.width)  e.width  = cap.maxImageExtent.width;
		if (e.height < cap.minImageExtent.height) e.height = cap.minImageExtent.height;
		if (e.height > cap.maxImageExtent.height) e.height = cap.maxImageExtent.height;
	}
	if (e.width == 0 || e.height == 0) return false;

	VkSwapchainKHR old = g_swapchain;
	VkSwapchainCreateInfoKHR sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	sci.surface = g_surface;
	sci.minImageCount = cap.minImageCount < 3 ? 3 : cap.minImageCount;
	if (cap.maxImageCount && sci.minImageCount > cap.maxImageCount)
		sci.minImageCount = cap.maxImageCount;
	sci.imageFormat = g_format;
	sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	sci.imageExtent = e;
	sci.imageArrayLayers = 1;
	sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	sci.preTransform = cap.currentTransform;
	sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;   /* always supported */
	sci.clipped = VK_TRUE;
	sci.oldSwapchain = old;
	VkSwapchainKHR sc = VK_NULL_HANDLE;
	VkResult r = vkCreateSwapchainKHR(g_device, &sci, nullptr, &sc);
	vk_check(r, "vkCreateSwapchainKHR");
	if (old) vkDestroySwapchainKHR(g_device, old, nullptr);
	g_swapchain = sc;
	if (r != VK_SUCCESS) { g_swapchain = VK_NULL_HANDLE; return false; }
	g_extent = e;

	vkGetSwapchainImagesKHR(g_device, g_swapchain, &g_frame_count, nullptr);
	g_images.resize(g_frame_count);
	vkGetSwapchainImagesKHR(g_device, g_swapchain, &g_frame_count, g_images.data());
	for (VkSemaphore sem : g_rendered) vkDestroySemaphore(g_device, sem, nullptr);
	g_rendered.assign(g_frame_count, VK_NULL_HANDLE);
	VkSemaphoreCreateInfo sem_info = {};
	sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	for (VkSemaphore &sem : g_rendered)
		vk_check(vkCreateSemaphore(g_device, &sem_info, nullptr, &sem), "vkCreateSemaphore");
	g_swap_dirty = false;
	return true;
}

/* ------------------------------------------------------------------------ */
/*  Init                                                                     */
/* ------------------------------------------------------------------------ */

int vk_video_init(void *sdl_window) {
	SDL_Window *win = (SDL_Window *)sdl_window;

	/* --- instance ----------------------------------------------------- */
	uint32_t ext_count = 0;
	const char *const *ext_names = SDL_Vulkan_GetInstanceExtensions(&ext_count);
	std::vector<const char *> exts(ext_names, ext_names + ext_count);

	VkApplicationInfo app = {};
	app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &app;
	ici.enabledExtensionCount = ext_count;
	ici.ppEnabledExtensionNames = exts.data();
	vk_check(vkCreateInstance(&ici, nullptr, &g_instance), "vkCreateInstance");
	if (g_instance == VK_NULL_HANDLE) return 0;

	/* --- surface -------------------------------------------------------- */
	if (!SDL_Vulkan_CreateSurface(win, g_instance, nullptr, &g_surface)) {
		fprintf(stderr, "Vulkan: SDL_Vulkan_CreateSurface failed\n");
		return 0;
	}
	if (g_surface == VK_NULL_HANDLE) return 0;

	/* --- physical device ------------------------------------------------ */
	uint32_t dev_count = 0;
	vkEnumeratePhysicalDevices(g_instance, &dev_count, nullptr);
	std::vector<VkPhysicalDevice> devs(dev_count);
	vkEnumeratePhysicalDevices(g_instance, &dev_count, devs.data());
	if (dev_count == 0) {
		fprintf(stderr, "Vulkan: no physical devices\n");
		return 0;
	}
	/* Prefer real GPUs over software rasterizers, among those that can present */
	int best = -1;
	for (VkPhysicalDevice d : devs) {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(d, &props);
		uint32_t n = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(d, &n, nullptr);
		std::vector<VkQueueFamilyProperties> q(n);
		vkGetPhysicalDeviceQueueFamilyProperties(d, &n, q.data());
		bool usable = false;
		for (uint32_t i = 0; i < n; i++) {
			VkBool32 present = VK_FALSE;
			vkGetPhysicalDeviceSurfaceSupportKHR(d, i, g_surface, &present);
			if (present && (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) usable = true;
		}
		int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 :
		            props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 :
		            props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
		if (usable && score > best) { best = score; g_phys = d; }
	}
	if (best < 0) {
		fprintf(stderr, "Vulkan: no device can present to this window\n");
		return 0;
	}
	VkPhysicalDeviceProperties chosen;
	vkGetPhysicalDeviceProperties(g_phys, &chosen);
	fprintf(stderr, "Vulkan device: %s%s\n", chosen.deviceName,
	        best == 0 ? " (SOFTWARE rendering)" : "");

	/* --- queue family (present-capable graphics) ------------------------ */
	uint32_t fam_count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &fam_count, nullptr);
	std::vector<VkQueueFamilyProperties> fams(fam_count);
	vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &fam_count, fams.data());
	g_queue_family = ~0u;
	for (uint32_t i = 0; i < fam_count; i++) {
		if (fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
			VkBool32 present = VK_FALSE;
			vkGetPhysicalDeviceSurfaceSupportKHR(g_phys, i, g_surface, &present);
			if (present) { g_queue_family = i; break; }
		}
	}
	if (g_queue_family == ~0u) {
		fprintf(stderr, "Vulkan: no present-capable graphics queue family\n");
		return 0;
	}

	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = {};
	qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	qci.queueFamilyIndex = g_queue_family;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;
	const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkDeviceCreateInfo dci = {};
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = 1;
	dci.ppEnabledExtensionNames = dev_exts;
	vk_check(vkCreateDevice(g_phys, &dci, nullptr, &g_device), "vkCreateDevice");
	if (g_device == VK_NULL_HANDLE) return 0;
	vkGetDeviceQueue(g_device, g_queue_family, 0, &g_queue);

	/* --- surface format + swapchain ------------------------------------- */
	uint32_t fmt_count = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &fmt_count, nullptr);
	std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
	vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &fmt_count, fmts.data());
	if (fmt_count == 0) {
		fprintf(stderr, "Vulkan: surface has no formats\n");
		return 0;
	}
	g_format = fmts[0].format;
	for (auto &f : fmts)
		if (f.format == VK_FORMAT_B8G8R8A8_UNORM) { g_format = f.format; break; }
	if (!create_swapchain()) return 0;

	/* --- sync objects + command pool/buffer ----------------------------- */
	VkSemaphoreCreateInfo sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	vk_check(vkCreateSemaphore(g_device, &sci, nullptr, &g_acquired), "vkCreateSemaphore");
	VkFenceCreateInfo fci = {};
	fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	vk_check(vkCreateFence(g_device, &fci, nullptr, &g_fence), "vkCreateFence");

	VkCommandPoolCreateInfo cpci = {};
	cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpci.queueFamilyIndex = g_queue_family;
	cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	vk_check(vkCreateCommandPool(g_device, &cpci, nullptr, &g_cmd_pool), "vkCreateCommandPool");
	if (g_cmd_pool == VK_NULL_HANDLE) return 0;

	VkCommandBufferAllocateInfo cbai = {};
	cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cbai.commandPool = g_cmd_pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = 1;
	vk_check(vkAllocateCommandBuffers(g_device, &cbai, &g_cmd), "vkAllocateCommandBuffers");

	g_ready = 1;
	return 1;
}

int vk_video_available(void) { return g_ready; }

void vk_video_set_size(int guest_w, int guest_h, int win_w, int win_h) {
	g_guest_w = guest_w;
	g_guest_h = guest_h;
	g_win_w = win_w;
	g_win_h = win_h;
	if (guest_w > 0 && guest_h > 0) {
		int s = win_w / guest_w;
		g_scale = (s >= 2) ? s : 1;
	}
	if (g_ready && (win_w != (int)g_extent.width || win_h != (int)g_extent.height))
		g_swap_dirty = true;
}

void vk_video_set_filter(int linear) { g_linear = linear ? 1 : 0; }
void vk_video_set_integer_scale(int on) { g_integer = on ? 1 : 0; }

/* ------------------------------------------------------------------------ */
/*  Present                                                                   */
/* ------------------------------------------------------------------------ */

int vk_video_present(const void *pixels, int pitch, int x, int y, int w, int h) {
	if (!g_ready) return -1;
	if (g_guest_w <= 0 || g_guest_h <= 0) return -1;
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || x >= g_guest_w || y >= g_guest_h)
		return -1;
	if (w > g_guest_w - x) w = g_guest_w - x;
	if (h > g_guest_h - y) h = g_guest_h - y;

	/* Wait until the GPU has finished with the previous frame. */
	vkWaitForFences(g_device, 1, &g_fence, VK_TRUE, UINT64_MAX);

	if ((g_swap_dirty || !g_swapchain) && !create_swapchain()) return -1;
	if (g_src_w != g_guest_w || g_src_h != g_guest_h) {
		if (create_src_image(g_guest_w, g_guest_h) != VK_SUCCESS) return -1;
	}

	/* Copy the full host surface into the staging buffer (row by row so we
	 * never read past the end of the last row). The host surface is ARGB8888
	 * in memory (masks A=0xFF000000, R=0xFF0000, G=0xFF00, B=0xFF) and the
	 * source image is B8G8R8A8, whose byte order is B,G,R,A — the same as
	 * the host words read little-endian — so pixels copy verbatim. */
	VkDeviceSize sz = (VkDeviceSize)g_guest_w * g_guest_h * 4;
	if (g_staging_sz < sz) {
		if (create_staging(sz) != VK_SUCCESS) return -1;
	}
	const int copy_w = g_guest_w < pitch / 4 ? g_guest_w : pitch / 4;
	for (int row = 0; row < g_guest_h; row++) {
		const uint8_t *srow = (const uint8_t *)((const char *)pixels + (size_t)row * pitch);
		uint8_t *drow = (uint8_t *)((char *)g_staging_map + (size_t)row * g_guest_w * 4);
		memcpy(drow, srow, (size_t)copy_w * 4);
	}

	uint32_t present_idx = 0;
	VkResult ar = vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX,
										g_acquired, VK_NULL_HANDLE, &present_idx);
	if (ar == VK_ERROR_OUT_OF_DATE_KHR) { g_swap_dirty = true; return -1; }
	if (ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR) {
		vk_check(ar, "vkAcquireNextImageKHR");
		return -1;
	}

	vkResetFences(g_device, 1, &g_fence);
	vkResetCommandBuffer(g_cmd, 0);
	VkCommandBufferBeginInfo bi = {};
	bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vk_check(vkBeginCommandBuffer(g_cmd, &bi), "vkBeginCommandBuffer");

	/* Staging -> guest image. */
	barrier(g_cmd, g_src_image, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy bic = {};
	bic.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	bic.imageOffset = { 0, 0, 0 };
	bic.imageExtent = { (uint32_t)g_guest_w, (uint32_t)g_guest_h, 1 };
	vkCmdCopyBufferToImage(g_cmd, g_staging, g_src_image,
							VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
	barrier(g_cmd, g_src_image, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	/* Blit guest image -> swapchain image (aspect-fit, centred). With
	 * integer scaling, snap the scale factor to an integer instead. */
	int dw = (int)g_extent.width, dh = (int)g_extent.height;
	int rw = dw, rh = dh, rx = 0, ry = 0;
	if (g_guest_w > 0 && g_guest_h > 0 && dw > 0 && dh > 0) {
		double a = (double)g_guest_w / (double)g_guest_h;
		if (g_integer) {
			int s = dw / g_guest_w;
			if (dh / g_guest_h < s) s = dh / g_guest_h;
			if (s < 1) s = 1;
			rw = g_guest_w * s;
			rh = g_guest_h * s;
		}
		else if ((double)dw / (double)dh > a) { rh = dh; rw = (int)(dh * a); }
		else { rw = dw; rh = (int)(dw / a); }
		rx = (dw - rw) / 2;
		ry = (dh - rh) / 2;
	}
	barrier(g_cmd, g_images[present_idx], 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkImageBlit bl = {};
	bl.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	bl.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	bl.srcOffsets[0] = { 0, 0, 0 };
	bl.srcOffsets[1] = { (int32_t)g_guest_w, (int32_t)g_guest_h, 1 };
	bl.dstOffsets[0] = { rx, ry, 0 };
	bl.dstOffsets[1] = { rx + rw, ry + rh, 1 };
	vkCmdBlitImage(g_cmd, g_src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					g_images[present_idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &bl, g_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

	/* Transition the swapchain image to presentable. */
	barrier(g_cmd, g_images[present_idx], VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
			0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

	vk_check(vkEndCommandBuffer(g_cmd), "vkEndCommandBuffer");

	VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	VkSubmitInfo si = {};
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.waitSemaphoreCount = 1;
	si.pWaitSemaphores = &g_acquired;
	si.pWaitDstStageMask = &wait_stage;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &g_cmd;
	si.signalSemaphoreCount = 1;
	si.pSignalSemaphores = &g_rendered[present_idx];
	vk_check(vkQueueSubmit(g_queue, 1, &si, g_fence), "vkQueueSubmit");

	VkPresentInfoKHR pi = {};
	pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &g_rendered[present_idx];
	pi.swapchainCount = 1;
	pi.pSwapchains = &g_swapchain;
	pi.pImageIndices = &present_idx;
	VkResult pr = vkQueuePresentKHR(g_queue, &pi);
	if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR)
		g_swap_dirty = true;
	else
		vk_check(pr, "vkQueuePresentKHR");

	return 0;
}

void vk_video_shutdown(void) {
	if (!g_ready) return;
	vkDeviceWaitIdle(g_device);
	if (g_staging) {
		vkDestroyBuffer(g_device, g_staging, nullptr);
		vkFreeMemory(g_device, g_staging_mem, nullptr);
		g_staging = VK_NULL_HANDLE;
		g_staging_mem = VK_NULL_HANDLE;
		g_staging_map = NULL;
	}
	if (g_src_image) {
		vkDestroyImageView(g_device, g_src_view, nullptr);
		vkDestroyImage(g_device, g_src_image, nullptr);
		vkFreeMemory(g_device, g_src_mem, nullptr);
		g_src_view = VK_NULL_HANDLE;
		g_src_image = VK_NULL_HANDLE;
		g_src_mem = VK_NULL_HANDLE;
	}
	vkDestroySemaphore(g_device, g_acquired, nullptr);
	for (VkSemaphore sem : g_rendered) vkDestroySemaphore(g_device, sem, nullptr);
	g_rendered.clear();
	vkDestroyFence(g_device, g_fence, nullptr);
	vkDestroyCommandPool(g_device, g_cmd_pool, nullptr);
	vkDestroySwapchainKHR(g_device, g_swapchain, nullptr);
	g_swapchain = VK_NULL_HANDLE;
	vkDestroySurfaceKHR(g_instance, g_surface, nullptr);
	vkDestroyDevice(g_device, nullptr);
	vkDestroyInstance(g_instance, nullptr);
	g_ready = 0;
	g_frame_count = 0;
	/* so a later vk_video_init() starts clean */
	g_swapchain = VK_NULL_HANDLE;
	g_surface = VK_NULL_HANDLE;
	g_staging_sz = 0;
	g_src_w = g_src_h = 0;
	g_swap_dirty = false;
}
