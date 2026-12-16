// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_window_layers.h"

#include "dxr_session.h"
#include "dxr_swapchain_d3d12.h"

#include <algorithm>

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/variant/typed_array.hpp>

using namespace godot;

#ifdef _WIN32
#include "dxr_d3d12.h" // last: windows.h, for wglGetProcAddress
#else
#include <dlfcn.h>
#endif

namespace dxr {

namespace {

// Swapchain image structs of XR_KHR_D3D12_enable, XR_KHR_vulkan_enable,
// XR_KHR_opengl_enable and XR_KHR_metal_enable, declared here so no graphics
// API header is needed (openxr_platform.h). The layouts are fixed by the spec
// (VkImage is a 64-bit handle).

struct ImageD3D12 {
	XrStructureType type;
	void *next;
	void *texture; // ID3D12Resource *
};
struct ImageVulkan {
	XrStructureType type;
	void *next;
	uint64_t image; // VkImage
};
struct ImageOpenGL {
	XrStructureType type;
	void *next;
	uint32_t image;
};
struct ImageMetal {
	XrStructureType type;
	void *next;
	const void *texture; // id<MTLTexture>
};

struct Format {
	int64_t native;
	RenderingDevice::DataFormat rd; // how Godot views the image
};

// 8-bit RGBA, sRGB first: Godot's 2D output holds sRGB-encoded values and a
// raw copy keeps them (BGRA would swap the channels). On D3D12 the runtime
// makes its images TYPELESS, so a UNORM view of the sRGB image is valid (as
// for the projection swapchain).
const Format FORMATS_D3D12[] = {
	{ 29 /* DXGI_FORMAT_R8G8B8A8_UNORM_SRGB */, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM },
	{ 28 /* DXGI_FORMAT_R8G8B8A8_UNORM */, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM },
};
const Format FORMATS_VULKAN[] = {
	{ 43 /* VK_FORMAT_R8G8B8A8_SRGB */, RenderingDevice::DATA_FORMAT_R8G8B8A8_SRGB },
	{ 37 /* VK_FORMAT_R8G8B8A8_UNORM */, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM },
};
const Format FORMATS_METAL[] = {
	{ 71 /* MTLPixelFormatRGBA8Unorm_sRGB */, RenderingDevice::DATA_FORMAT_R8G8B8A8_SRGB },
	{ 70 /* MTLPixelFormatRGBA8Unorm */, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM },
};
const Format FORMATS_OPENGL[] = {
	{ 0x8C43 /* GL_SRGB8_ALPHA8 */, RenderingDevice::DATA_FORMAT_MAX },
	{ 0x8058 /* GL_RGBA8 */, RenderingDevice::DATA_FORMAT_MAX },
};

#ifdef _WIN32
// The GL calls the copy makes: framebuffer objects and a blit (GL 3.0, in
// the 3.3 context Godot's Compatibility renderer asks for, so looked up on
// the current context) and GL 1.1 state calls (exported by opengl32.dll).
struct GlBlit {
	void(WINAPI *GenFramebuffers)(int32_t, uint32_t *) = nullptr;
	void(WINAPI *DeleteFramebuffers)(int32_t, const uint32_t *) = nullptr;
	void(WINAPI *BindFramebuffer)(uint32_t, uint32_t) = nullptr;
	void(WINAPI *FramebufferTexture2D)(uint32_t, uint32_t, uint32_t, uint32_t, int32_t) = nullptr;
	void(WINAPI *BlitFramebuffer)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t) = nullptr;
	void(WINAPI *GetIntegerv)(uint32_t, int32_t *) = nullptr;
	uint8_t(WINAPI *IsEnabled)(uint32_t) = nullptr;
	void(WINAPI *Enable)(uint32_t) = nullptr;
	void(WINAPI *Disable)(uint32_t) = nullptr;
	bool ok = false;
};

constexpr uint32_t GL_TEXTURE_2D_ = 0x0DE1;
constexpr uint32_t GL_READ_FRAMEBUFFER_ = 0x8CA8;
constexpr uint32_t GL_DRAW_FRAMEBUFFER_ = 0x8CA9;
constexpr uint32_t GL_READ_FRAMEBUFFER_BINDING_ = 0x8CAA;
constexpr uint32_t GL_DRAW_FRAMEBUFFER_BINDING_ = 0x8CA6;
constexpr uint32_t GL_COLOR_ATTACHMENT0_ = 0x8CE0;
constexpr uint32_t GL_COLOR_BUFFER_BIT_ = 0x4000;
constexpr uint32_t GL_NEAREST_ = 0x2600;
constexpr uint32_t GL_SCISSOR_TEST_ = 0x0C11;
constexpr uint32_t GL_FRAMEBUFFER_SRGB_ = 0x8DB9;

const GlBlit &gl_blit() {
	static GlBlit gl;
	static bool looked_up = false;
	if (!looked_up) {
		looked_up = true;
		using PFN_wglGetProcAddress = PROC(WINAPI *)(LPCSTR);
		HMODULE module = GetModuleHandleW(L"opengl32.dll");
		auto wgl_get_proc_address = module ? reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(module, "wglGetProcAddress")) : nullptr;
		if (wgl_get_proc_address) {
			gl.GenFramebuffers = reinterpret_cast<decltype(gl.GenFramebuffers)>(wgl_get_proc_address("glGenFramebuffers"));
			gl.DeleteFramebuffers = reinterpret_cast<decltype(gl.DeleteFramebuffers)>(wgl_get_proc_address("glDeleteFramebuffers"));
			gl.BindFramebuffer = reinterpret_cast<decltype(gl.BindFramebuffer)>(wgl_get_proc_address("glBindFramebuffer"));
			gl.FramebufferTexture2D = reinterpret_cast<decltype(gl.FramebufferTexture2D)>(wgl_get_proc_address("glFramebufferTexture2D"));
			gl.BlitFramebuffer = reinterpret_cast<decltype(gl.BlitFramebuffer)>(wgl_get_proc_address("glBlitFramebuffer"));
			gl.GetIntegerv = reinterpret_cast<decltype(gl.GetIntegerv)>(GetProcAddress(module, "glGetIntegerv"));
			gl.IsEnabled = reinterpret_cast<decltype(gl.IsEnabled)>(GetProcAddress(module, "glIsEnabled"));
			gl.Enable = reinterpret_cast<decltype(gl.Enable)>(GetProcAddress(module, "glEnable"));
			gl.Disable = reinterpret_cast<decltype(gl.Disable)>(GetProcAddress(module, "glDisable"));
		}
		gl.ok = gl.GenFramebuffers && gl.DeleteFramebuffers && gl.BindFramebuffer && gl.FramebufferTexture2D && gl.BlitFramebuffer &&
				gl.GetIntegerv && gl.IsEnabled && gl.Enable && gl.Disable;
		if (!gl.ok) {
			log_warn("the OpenGL driver has no framebuffer blit; DisplayXRWindowUI is not shown in 3D.");
		}
	}
	return gl;
}
#endif

class XrLayerSwapchain : public LayerSwapchain {
public:
	~XrLayerSwapchain() override {
		if (acquired) {
			release();
		}
#ifdef _WIN32
		if (gl_framebuffers[0] != 0) {
			gl_blit().DeleteFramebuffers(2, gl_framebuffers); // on the GL thread, as the copies
		}
#endif
		if (RenderingDevice *rd = RenderingServer::get_singleton()->get_rendering_device()) {
			for (const RID &rid : rd_framebuffers) {
				rd->free_rid(rid);
			}
			for (const RID &rid : rd_images) {
				rd->free_rid(rid); // Godot's view only; the runtime owns the image
			}
		}
		if (handle != XR_NULL_HANDLE) {
			xrDestroySwapchain_(handle);
		}
	}

	bool create(const Session &p_session, GraphicsApi p_api, uint32_t p_width, uint32_t p_height);

	bool acquire() override {
		if (acquired && waited) {
			return true; // not released since: waiting again is out of order
		}
		if (!acquired) {
			XrSwapchainImageAcquireInfo acquire_info = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
			if (XR_FAILED(xrAcquireSwapchainImage_(handle, &acquire_info, &index))) {
				return false;
			}
			acquired = true;
		}
		// An image that timed out stays acquired and is waited on again next
		// frame: OpenXR allows no release before a successful wait.
		XrSwapchainImageWaitInfo wait_info = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
		wait_info.timeout = 100000000; // 100 ms
		waited = xrWaitSwapchainImage_(handle, &wait_info) == XR_SUCCESS;
		return waited;
	}

	bool copy_from(const RID &p_texture, bool p_bottom_up) override {
		if (!waited) {
			return false;
		}
		RenderingServer *rs = RenderingServer::get_singleton();
		if (api == GraphicsApi::OPENGL) {
#ifdef _WIN32
			return copy_from_gl((uint32_t)rs->texture_get_native_handle(p_texture), p_bottom_up);
#else
			return false;
#endif
		}
		RenderingDevice *rd = rs->get_rendering_device();
		const RID source = rs->texture_get_rd_texture(p_texture);
		if (!rd || !source.is_valid() || index >= rd_images.size()) {
			return false;
		}
		if (rd->texture_copy(source, rd_images[index], Vector3(), Vector3(), Vector3((real_t)size.x, (real_t)size.y, 1), 0, 0, 0, 0) != OK) {
			return false;
		}
		// The runtime takes the image back as a colour target
		// (COLOR_ATTACHMENT_OPTIMAL / RENDER_TARGET), but the copy leaves it
		// a copy destination. An empty pass that loads and stores it makes
		// Godot's render graph put it back, with the barrier that also makes
		// the copy visible, as Godot's own OpenXR images end every frame.
		rd->draw_list_begin(rd_framebuffers[index]);
		rd->draw_list_end();
		return true;
	}

	void release() override {
		if (!acquired || !waited) {
			return; // a timed-out image is kept until its wait succeeds
		}
		XrSwapchainImageReleaseInfo release_info = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
		xrReleaseSwapchainImage_(handle, &release_info);
		acquired = false;
		waited = false;
	}

	XrSwapchain get_handle() const override { return handle; }

private:
#ifdef _WIN32
	// A framebuffer blit, which can flip the rows (p_bottom_up, see
	// LayerSwapchain::copy_from()): a raw copy showed a Local2D layer upside
	// down. It leaves Godot's framebuffer bindings, scissor test and sRGB
	// write as it found them; sRGB write off copies the stored values as
	// they are.
	bool copy_from_gl(uint32_t p_source, bool p_bottom_up) {
		const GlBlit &gl = gl_blit();
		if (!gl.ok || p_source == 0 || index >= gl_images.size()) {
			return false;
		}
		if (gl_framebuffers[0] == 0) {
			gl.GenFramebuffers(2, gl_framebuffers);
		}
		int32_t read_binding = 0;
		int32_t draw_binding = 0;
		gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &read_binding);
		gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &draw_binding);
		const bool scissor = gl.IsEnabled(GL_SCISSOR_TEST_) != 0;
		const bool srgb = gl.IsEnabled(GL_FRAMEBUFFER_SRGB_) != 0;
		if (scissor) {
			gl.Disable(GL_SCISSOR_TEST_);
		}
		if (srgb) {
			gl.Disable(GL_FRAMEBUFFER_SRGB_);
		}
		gl.BindFramebuffer(GL_READ_FRAMEBUFFER_, gl_framebuffers[0]);
		gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_TEXTURE_2D_, p_source, 0);
		gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, gl_framebuffers[1]);
		gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_TEXTURE_2D_, gl_images[index], 0);
		gl.BlitFramebuffer(0, 0, size.x, size.y, 0, p_bottom_up ? size.y : 0, size.x, p_bottom_up ? 0 : size.y, GL_COLOR_BUFFER_BIT_, GL_NEAREST_);
		gl.BindFramebuffer(GL_READ_FRAMEBUFFER_, (uint32_t)read_binding);
		gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, (uint32_t)draw_binding);
		if (srgb) {
			gl.Enable(GL_FRAMEBUFFER_SRGB_);
		}
		if (scissor) {
			gl.Enable(GL_SCISSOR_TEST_);
		}
		return true;
	}
#endif

	template <typename T>
	bool enumerate(PFN_xrEnumerateSwapchainImages p_enumerate, XrStructureType p_type, std::vector<T> &r_images) {
		uint32_t count = 0;
		XrResult result = p_enumerate(handle, 0, &count, nullptr);
		if (XR_SUCCEEDED(result) && count > 0) {
			r_images.assign(count, T{ p_type, nullptr, {} });
			result = p_enumerate(handle, count, &count, (XrSwapchainImageBaseHeader *)r_images.data());
		}
		if (XR_FAILED(result) || count == 0) {
			log_warn("could not list the window UI swapchain images: ", xr_str(result));
			return false;
		}
		return true;
	}

	GraphicsApi api = GraphicsApi::D3D12;
	XrSwapchain handle = XR_NULL_HANDLE;
	Vector2i size;
	std::vector<RID> rd_images; // D3D12, Vulkan, Metal
	std::vector<RID> rd_framebuffers; // one per image, for the layout pass
	std::vector<uint32_t> gl_images; // OpenGL
#ifdef _WIN32
	uint32_t gl_framebuffers[2] = {}; // OpenGL: the copy's read and draw framebuffers
#endif
	uint32_t index = 0;
	bool acquired = false;
	bool waited = false;

	PFN_xrDestroySwapchain xrDestroySwapchain_ = nullptr;
	PFN_xrAcquireSwapchainImage xrAcquireSwapchainImage_ = nullptr;
	PFN_xrWaitSwapchainImage xrWaitSwapchainImage_ = nullptr;
	PFN_xrReleaseSwapchainImage xrReleaseSwapchainImage_ = nullptr;
};

bool XrLayerSwapchain::create(const Session &p_session, GraphicsApi p_api, uint32_t p_width, uint32_t p_height) {
	auto enumerate_formats = reinterpret_cast<PFN_xrEnumerateSwapchainFormats>(p_session.get_function("xrEnumerateSwapchainFormats"));
	auto create_swapchain = reinterpret_cast<PFN_xrCreateSwapchain>(p_session.get_function("xrCreateSwapchain"));
	auto enumerate_images = reinterpret_cast<PFN_xrEnumerateSwapchainImages>(p_session.get_function("xrEnumerateSwapchainImages"));
	xrDestroySwapchain_ = reinterpret_cast<PFN_xrDestroySwapchain>(p_session.get_function("xrDestroySwapchain"));
	xrAcquireSwapchainImage_ = reinterpret_cast<PFN_xrAcquireSwapchainImage>(p_session.get_function("xrAcquireSwapchainImage"));
	xrWaitSwapchainImage_ = reinterpret_cast<PFN_xrWaitSwapchainImage>(p_session.get_function("xrWaitSwapchainImage"));
	xrReleaseSwapchainImage_ = reinterpret_cast<PFN_xrReleaseSwapchainImage>(p_session.get_function("xrReleaseSwapchainImage"));
	if (!enumerate_formats || !create_swapchain || !enumerate_images || !xrDestroySwapchain_ ||
			!xrAcquireSwapchainImage_ || !xrWaitSwapchainImage_ || !xrReleaseSwapchainImage_) {
		return false;
	}

	const XrSession session = p_session.get_session();
	uint32_t count = 0;
	enumerate_formats(session, 0, &count, nullptr);
	std::vector<int64_t> offered(count);
	if (count > 0) {
		enumerate_formats(session, count, &count, offered.data());
	}
	const Format *formats = FORMATS_OPENGL;
	switch (p_api) {
		case GraphicsApi::D3D12:
			formats = FORMATS_D3D12;
			break;
		case GraphicsApi::VULKAN:
			formats = FORMATS_VULKAN;
			break;
		case GraphicsApi::METAL:
			formats = FORMATS_METAL;
			break;
		case GraphicsApi::OPENGL:
			break;
	}
	const Format *format = nullptr;
	for (int i = 0; i < 2 && !format; i++) {
		if (std::find(offered.begin(), offered.end(), formats[i].native) != offered.end()) {
			format = &formats[i];
		}
	}
	if (!format) {
		log_warn("the runtime offers no RGBA8 format for window UI layers.");
		return false;
	}

	XrSwapchainCreateInfo info = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
	if (p_api == GraphicsApi::D3D12) {
		info.usageFlags |= XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT; // the UNORM view
	}
	info.format = format->native;
	info.sampleCount = 1;
	info.width = p_width;
	info.height = p_height;
	info.faceCount = 1;
	info.arraySize = 1;
	info.mipCount = 1;
	const XrResult result = create_swapchain(session, &info, &handle);
	if (XR_FAILED(result)) {
		log_warn("xrCreateSwapchain for a window UI layer failed: ", xr_str(result));
		handle = XR_NULL_HANDLE;
		return false;
	}
	api = p_api;
	size = Vector2i((int32_t)p_width, (int32_t)p_height);

	if (p_api == GraphicsApi::OPENGL) {
		std::vector<ImageOpenGL> images;
		if (!enumerate(enumerate_images, XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR, images)) {
			return false;
		}
		for (const ImageOpenGL &image : images) {
			gl_images.push_back(image.image);
		}
	} else {
		std::vector<uint64_t> natives;
		if (p_api == GraphicsApi::D3D12) {
			std::vector<ImageD3D12> images;
			if (!enumerate(enumerate_images, XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR, images)) {
				return false;
			}
			for (const ImageD3D12 &image : images) {
				natives.push_back((uint64_t)(uintptr_t)image.texture);
			}
		} else if (p_api == GraphicsApi::METAL) {
			std::vector<ImageMetal> images;
			if (!enumerate(enumerate_images, XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR, images)) {
				return false;
			}
			for (const ImageMetal &image : images) {
				natives.push_back((uint64_t)(uintptr_t)image.texture);
			}
		} else {
			std::vector<ImageVulkan> images;
			if (!enumerate(enumerate_images, XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR, images)) {
				return false;
			}
			for (const ImageVulkan &image : images) {
				natives.push_back(image.image);
			}
		}
		RenderingDevice *rd = RenderingServer::get_singleton()->get_rendering_device();
		if (!rd) {
			return false;
		}
		BitField<RenderingDevice::TextureUsageBits> usage = RenderingDevice::TEXTURE_USAGE_SAMPLING_BIT;
		usage.set_flag(RenderingDevice::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT);
		usage.set_flag(RenderingDevice::TEXTURE_USAGE_CAN_COPY_TO_BIT);
		for (uint64_t native : natives) {
			const RID rid = rd->texture_create_from_extension(RenderingDevice::TEXTURE_TYPE_2D, format->rd,
					RenderingDevice::TEXTURE_SAMPLES_1, usage, native, p_width, p_height, 1, 1, 1);
			if (!rid.is_valid()) {
				return false;
			}
			rd_images.push_back(rid);
			TypedArray<RID> attachments;
			attachments.push_back(rid);
			const RID framebuffer = rd->framebuffer_create(attachments);
			if (!framebuffer.is_valid()) {
				return false;
			}
			rd_framebuffers.push_back(framebuffer);
		}
	}
	log_info("window UI swapchain ", (int64_t)p_width, "x", (int64_t)p_height, ", format ", format->native);
	return true;
}

} // namespace

void wait_gpu_idle(GraphicsApi p_api) {
	if (p_api == GraphicsApi::OPENGL) {
#ifdef _WIN32
		using PFN_glFinish = void(WINAPI *)();
		HMODULE gl = GetModuleHandleW(L"opengl32.dll");
		if (auto finish = gl ? reinterpret_cast<PFN_glFinish>(GetProcAddress(gl, "glFinish")) : nullptr) {
			finish(); // on the GL context current on this (the render) thread
		}
#endif
		return; // window UI layers copy only with WGL
	}
	RenderingDevice *rd = RenderingServer::get_singleton()->get_rendering_device();
	if (!rd) {
		return;
	}
	void *device = (void *)(uintptr_t)rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0);
	if (!device) {
		return;
	}
	if (p_api == GraphicsApi::D3D12) {
		wait_queue_idle((ID3D12Device *)device,
				(ID3D12CommandQueue *)(uintptr_t)rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0));
		return;
	}
	if (p_api == GraphicsApi::METAL) {
#ifdef __APPLE__
		wait_metal_queue_idle((void *)(uintptr_t)rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0));
#endif
		return;
	}
	// Vulkan: through the loader Godot loaded, so the runtime's layers see it.
	using PFN_vkDeviceWaitIdle = int32_t(XRAPI_PTR *)(void *);
	PFN_vkDeviceWaitIdle wait_idle = nullptr;
#if defined(_WIN32)
	if (HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll")) {
		wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(GetProcAddress(vulkan, "vkDeviceWaitIdle"));
	}
#else
#if defined(__ANDROID__)
	const char *const names[] = { "libvulkan.so" };
#elif defined(__APPLE__)
	const char *const names[] = { "libvulkan.1.dylib", "libMoltenVK.dylib" };
#else
	const char *const names[] = { "libvulkan.so.1", "libvulkan.so" };
#endif
	for (const char *name : names) {
		if (void *vulkan = dlopen(name, RTLD_NOW | RTLD_NOLOAD)) {
			wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(dlsym(vulkan, "vkDeviceWaitIdle"));
			dlclose(vulkan); // drops only the reference RTLD_NOLOAD took
			if (wait_idle) {
				break;
			}
		}
	}
	if (!wait_idle) {
		wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(dlsym(RTLD_DEFAULT, "vkDeviceWaitIdle"));
	}
#endif
	if (wait_idle) {
		wait_idle(device);
	}
}

std::unique_ptr<LayerSwapchain> make_layer_swapchain(const Session &p_session, GraphicsApi p_api, uint32_t p_width, uint32_t p_height) {
	auto swapchain = std::make_unique<XrLayerSwapchain>();
	if (!swapchain->create(p_session, p_api, p_width, p_height)) {
		return nullptr; // the destructor drops what was made
	}
	return swapchain;
}

bool WindowLayers::is_drawable(const WindowLayerSource &p_source) {
	return p_source.texture.is_valid() && p_source.size.x > 0 && p_source.size.y > 0 &&
			(p_source.kind != WindowLayerSource::LOCAL_2D || p_source.rect.has_area());
}

WindowLayers::Layer *WindowLayers::find(uint64_t p_id) {
	for (Layer &l : layers) {
		if (l.id == p_id) {
			return &l;
		}
	}
	return nullptr;
}

void WindowLayers::find_or_make(const WindowLayerSource &p_source) {
	Layer *layer = find(p_source.id);
	if (!layer) {
		layers.emplace_back();
		layer = &layers.back();
		layer->id = p_source.id;
	}
	if (layer->size != p_source.size) {
		retire(std::move(layer->swapchain));
		layer->size = p_source.size;
		layer->failed = false;
	}
	if (!layer->swapchain && !layer->failed) {
		layer->swapchain = factory(p_source.size.x, p_source.size.y);
		layer->failed = !layer->swapchain; // tried again at the next size
	}
}

void WindowLayers::retire(std::unique_ptr<LayerSwapchain> p_swapchain) {
	if (p_swapchain) {
		retired.push_back({ std::move(p_swapchain), 0 });
	}
}

void WindowLayers::render(const std::vector<WindowLayerSource> &p_sources) {
	if (rendered) {
		return; // a second XR viewport this frame: the images are acquired
	}
	rendered = true;
	submitted.clear();
	for (size_t i = 0; i < retired.size();) {
		if (++retired[i].frames >= RETIRE_FRAMES) {
			retired[i] = std::move(retired.back());
			retired.pop_back();
		} else {
			i++;
		}
	}
	if (!factory) {
		return;
	}

	// Layers whose node is gone (or hidden).
	for (size_t i = 0; i < layers.size();) {
		bool wanted = false;
		for (const WindowLayerSource &s : p_sources) {
			wanted = wanted || s.id == layers[i].id;
		}
		if (wanted) {
			i++;
			continue;
		}
		retire(std::move(layers[i].swapchain));
		layers.erase(layers.begin() + i);
	}

	// Make every layer first: submitted points into `layers`, which must not
	// grow after the first pointer is taken.
	for (const WindowLayerSource &source : p_sources) {
		if (is_drawable(source)) {
			find_or_make(source);
		}
	}
	// Local2D layers first, then window-space layers.
	for (const WindowLayerSource::Kind kind : { WindowLayerSource::LOCAL_2D, WindowLayerSource::WINDOW_SPACE }) {
		render_kind(p_sources, kind);
	}
}

void WindowLayers::render_kind(const std::vector<WindowLayerSource> &p_sources, WindowLayerSource::Kind p_kind) {
	for (const WindowLayerSource &source : p_sources) {
		Layer *layer = source.kind == p_kind && is_drawable(source) ? find(source.id) : nullptr;
		if (!layer || !layer->swapchain || !layer->swapchain->acquire()) {
			continue;
		}
		layer->acquired = true;
		if (!layer->swapchain->copy_from(source.texture, p_kind == WindowLayerSource::LOCAL_2D)) {
			continue; // still released in release(), but not submitted
		}
		if (p_kind == WindowLayerSource::LOCAL_2D) {
			XrCompositionLayerLocal2DDXR &local = layer->local_2d;
			local = { XR_TYPE_COMPOSITION_LAYER_LOCAL_2D_DXR };
			// Premultiplied, as for window-space layers: without
			// UNPREMULTIPLIED_ALPHA_BIT the runtime blends "over" premultiplied.
			local.layerFlags = 0;
			local.subImage.swapchain = layer->swapchain->get_handle();
			local.subImage.imageRect.offset = { 0, 0 };
			local.subImage.imageRect.extent = { layer->size.x, layer->size.y };
			local.subImage.imageArrayIndex = 0;
			local.rect.offset = { source.rect.position.x, source.rect.position.y };
			local.rect.extent = { source.rect.size.x, source.rect.size.y };
			submitted.push_back((const XrCompositionLayerBaseHeader *)&local);
			continue;
		}
		XrCompositionLayerWindowSpaceDXR &info = layer->info;
		info = { XR_TYPE_COMPOSITION_LAYER_WINDOW_SPACE_DXR };
		// Godot's 2D output over a transparent background is premultiplied.
		// The runtime always blends window-space layers; SOURCE_ALPHA_BIT
		// clear means premultiplied, set means straight alpha.
		info.layerFlags = 0;
		info.subImage.swapchain = layer->swapchain->get_handle();
		info.subImage.imageRect.offset = { 0, 0 };
		info.subImage.imageRect.extent = { layer->size.x, layer->size.y };
		info.subImage.imageArrayIndex = 0;
		info.x = 0.0f;
		info.y = 0.0f;
		info.width = 1.0f;
		info.height = 1.0f;
		info.disparity = source.disparity;
		submitted.push_back((const XrCompositionLayerBaseHeader *)&info);
	}
}

void WindowLayers::release() {
	rendered = false;
	for (Layer &layer : layers) {
		if (layer.acquired) {
			layer.swapchain->release();
			layer.acquired = false;
		}
	}
}

void WindowLayers::clear() {
	release();
	submitted.clear();
	layers.clear();
	retired.clear();
}

} // namespace dxr
