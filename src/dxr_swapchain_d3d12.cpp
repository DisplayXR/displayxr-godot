// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_swapchain_d3d12.h"

#include "dxr_session.h"

using namespace godot;

#ifdef _WIN32

#include "dxr_d3d12.h"

namespace dxr {

namespace {

// DXGI format numbers (dxgiformat.h).
constexpr int64_t FMT_R8G8B8A8_UNORM = 28;
constexpr int64_t FMT_R8G8B8A8_UNORM_SRGB = 29;
constexpr int64_t FMT_B8G8R8A8_UNORM = 87;
constexpr int64_t FMT_B8G8R8A8_UNORM_SRGB = 91;

struct FormatChoice {
	int64_t dxgi;
	RenderingDevice::DataFormat rd;
	bool srgb;
};

// sRGB first. Godot writes sRGB-encoded values, so the image is viewed as
// UNORM on Godot's side (as Godot's own OpenXR module does) while the runtime
// reads it through an sRGB view. The runtime creates its swapchain resources
// TYPELESS (displayxr-runtime #1503), which is what allows the two views.
const FormatChoice FORMAT_PREFERENCE[] = {
	{ FMT_R8G8B8A8_UNORM_SRGB, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM, true },
	{ FMT_B8G8R8A8_UNORM_SRGB, RenderingDevice::DATA_FORMAT_B8G8R8A8_UNORM, true },
	{ FMT_R8G8B8A8_UNORM, RenderingDevice::DATA_FORMAT_R8G8B8A8_UNORM, false },
	{ FMT_B8G8R8A8_UNORM, RenderingDevice::DATA_FORMAT_B8G8R8A8_UNORM, false },
};

} // namespace

bool SwapchainD3D12::create(Session &p_session, RenderingDevice *p_rd, uint32_t p_width, uint32_t p_height, uint32_t p_layers) {
	destroy();
	if (!p_rd || p_width == 0 || p_height == 0 || p_layers == 0) {
		return false;
	}

	auto enumerate_formats = reinterpret_cast<PFN_xrEnumerateSwapchainFormats>(p_session.get_function("xrEnumerateSwapchainFormats"));
	auto create_swapchain = reinterpret_cast<PFN_xrCreateSwapchain>(p_session.get_function("xrCreateSwapchain"));
	auto enumerate_images = reinterpret_cast<PFN_xrEnumerateSwapchainImages>(p_session.get_function("xrEnumerateSwapchainImages"));
	xrDestroySwapchain_ = reinterpret_cast<PFN_xrDestroySwapchain>(p_session.get_function("xrDestroySwapchain"));
	xrAcquireSwapchainImage_ = reinterpret_cast<PFN_xrAcquireSwapchainImage>(p_session.get_function("xrAcquireSwapchainImage"));
	xrWaitSwapchainImage_ = reinterpret_cast<PFN_xrWaitSwapchainImage>(p_session.get_function("xrWaitSwapchainImage"));
	xrReleaseSwapchainImage_ = reinterpret_cast<PFN_xrReleaseSwapchainImage>(p_session.get_function("xrReleaseSwapchainImage"));
	if (!enumerate_formats || !create_swapchain || !enumerate_images || !xrDestroySwapchain_ ||
			!xrAcquireSwapchainImage_ || !xrWaitSwapchainImage_ || !xrReleaseSwapchainImage_) {
		log_error("the runtime lacks a swapchain function");
		return false;
	}

	const XrSession session = p_session.get_session();
	uint32_t count = 0;
	enumerate_formats(session, 0, &count, nullptr);
	std::vector<int64_t> formats(count);
	if (count > 0) {
		enumerate_formats(session, count, &count, formats.data());
	}

	const FormatChoice *choice = nullptr;
	for (const FormatChoice &want : FORMAT_PREFERENCE) {
		for (int64_t f : formats) {
			if (f == want.dxgi) {
				choice = &want;
				break;
			}
		}
		if (choice) {
			break;
		}
	}
	if (!choice) {
		log_error("the runtime offers no 8-bit RGBA swapchain format");
		return false;
	}
	if (!choice->srgb) {
		// Godot's sRGB-encoded bytes are then read as linear, so the colours
		// are off (too bright, washed out). Said once; the swapchain is remade
		// on every resize.
		static bool warned = false;
		if (!warned) {
			warned = true;
			log_warn("the runtime offers only UNORM swapchain formats, no sRGB one: Godot's sRGB-encoded image is read as linear, so colours will look washed out.");
		}
	}

	XrSwapchainCreateInfo info = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
	info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT;
	info.format = choice->dxgi;
	info.sampleCount = 1;
	info.width = p_width;
	info.height = p_height;
	info.faceCount = 1;
	info.arraySize = p_layers;
	info.mipCount = 1;

	XrResult result = create_swapchain(session, &info, &handle);
	if (XR_FAILED(result)) {
		log_error("xrCreateSwapchain ", (int64_t)p_width, "x", (int64_t)p_height, "x", (int64_t)p_layers, " failed: ", xr_str(result));
		handle = XR_NULL_HANDLE;
		return false;
	}

	uint32_t image_count = 0;
	enumerate_images(handle, 0, &image_count, nullptr);
	std::vector<SwapchainImageD3D12> images(image_count);
	for (SwapchainImageD3D12 &img : images) {
		img.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
		img.next = nullptr;
		img.texture = nullptr;
	}
	result = enumerate_images(handle, image_count, &image_count, (XrSwapchainImageBaseHeader *)images.data());
	if (XR_FAILED(result) || image_count == 0) {
		log_error("xrEnumerateSwapchainImages failed: ", xr_str(result));
		destroy();
		return false;
	}

	rd = p_rd;
	BitField<RenderingDevice::TextureUsageBits> usage = RenderingDevice::TEXTURE_USAGE_SAMPLING_BIT;
	usage.set_flag(RenderingDevice::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT);
	for (const SwapchainImageD3D12 &img : images) {
		RID rid = rd->texture_create_from_extension(
				p_layers > 1 ? RenderingDevice::TEXTURE_TYPE_2D_ARRAY : RenderingDevice::TEXTURE_TYPE_2D,
				choice->rd, RenderingDevice::TEXTURE_SAMPLES_1, usage,
				(uint64_t)img.texture, p_width, p_height, 1, p_layers, 1);
		if (!rid.is_valid()) {
			log_error("could not wrap a swapchain image as a Godot texture");
			destroy();
			return false;
		}
		textures.push_back(rid);
	}

	width = p_width;
	height = p_height;
	layers = p_layers;
	log_info("swapchain ", (int64_t)width, "x", (int64_t)height, ", ", (int64_t)layers, " layer(s), ",
			(int64_t)image_count, " images, DXGI format ", choice->dxgi);
	return true;
}

void SwapchainD3D12::destroy() {
	if (acquired) {
		release();
	}
	if (rd) {
		for (const RID &rid : textures) {
			// Frees Godot's view of the image only; the runtime owns the resource.
			rd->free_rid(rid);
		}
	}
	textures.clear();
	if (handle != XR_NULL_HANDLE && xrDestroySwapchain_) {
		xrDestroySwapchain_(handle);
	}
	handle = XR_NULL_HANDLE;
	rd = nullptr;
	width = height = layers = 0;
	current = 0;
	waiting = false;
}

bool SwapchainD3D12::acquire() {
	if (handle == XR_NULL_HANDLE) {
		return false;
	}
	if (acquired) {
		return true;
	}
	if (!waiting) {
		XrSwapchainImageAcquireInfo acquire_info = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
		XrResult result = xrAcquireSwapchainImage_(handle, &acquire_info, &pending_index);
		if (XR_FAILED(result)) {
			log_warn("xrAcquireSwapchainImage failed: ", xr_str(result));
			return false;
		}
		waiting = true;
	}
	XrSwapchainImageWaitInfo wait_info = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
	wait_info.timeout = 100000000; // 100 ms
	XrResult result = xrWaitSwapchainImage_(handle, &wait_info);
	if (result != XR_SUCCESS) {
		// Timed out (or failed): the image stays acquired and is waited on
		// again next frame. OpenXR allows no release before a successful wait,
		// and nothing may be rendered into it until then.
		static int timeouts = 0;
		if (timeouts++ < 5) {
			log_warn("xrWaitSwapchainImage: ", xr_str(result));
		}
		return false;
	}
	waiting = false;
	current = pending_index < textures.size() ? pending_index : 0;
	acquired = true;
	return true;
}

bool SwapchainD3D12::release() {
	if (!acquired || handle == XR_NULL_HANDLE) {
		return false;
	}
	acquired = false;
	XrSwapchainImageReleaseInfo release_info = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
	XrResult result = xrReleaseSwapchainImage_(handle, &release_info);
	if (XR_FAILED(result)) {
		log_warn("xrReleaseSwapchainImage failed: ", xr_str(result));
		return false;
	}
	return true;
}

RID SwapchainD3D12::get_current_texture() const {
	if (!acquired || current >= textures.size()) {
		return RID();
	}
	return textures[current];
}

void wait_queue_idle(ID3D12Device *p_device, ID3D12CommandQueue *p_queue) {
	if (!p_device || !p_queue) {
		return;
	}
	ID3D12Fence *fence = nullptr;
	if (FAILED(p_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void **)&fence))) {
		return;
	}
	HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (event && SUCCEEDED(p_queue->Signal(fence, 1))) {
		if (fence->GetCompletedValue() < 1 && SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
			WaitForSingleObject(event, 5000);
		}
	}
	if (event) {
		CloseHandle(event);
	}
	fence->Release();
}

} // namespace dxr

#else

// The plugin's own session is Windows / D3D12 only. Elsewhere DisplayXR runs
// on Godot's OpenXR module (displayxr_openxr.cpp) and this class is unused.
namespace dxr {

bool SwapchainD3D12::create(Session &, RenderingDevice *, uint32_t, uint32_t, uint32_t) {
	return false;
}
void SwapchainD3D12::destroy() {}
bool SwapchainD3D12::acquire() {
	return false;
}
bool SwapchainD3D12::release() {
	return false;
}
RID SwapchainD3D12::get_current_texture() const {
	return RID();
}
void wait_queue_idle(ID3D12Device *, ID3D12CommandQueue *) {}

} // namespace dxr

#endif
