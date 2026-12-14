// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The OpenXR swapchain Godot renders into, on Godot's own D3D12 device.
//
// Each swapchain image is wrapped as a Godot RenderingDevice texture
// (texture_create_from_extension, as Godot's own OpenXR module does), and
// the XR interface hands that texture to Godot as the viewport's color
// target: Godot draws straight into the runtime's image, no copy.

#pragma once

#include "dxr_common.h"

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/variant/rid.hpp>

#include <vector>

namespace dxr {

class Session;

class SwapchainD3D12 {
public:
	~SwapchainD3D12() { destroy(); }

	// p_layers = 2 for a multiview stereo target, 1 for a mono (2D) one.
	bool create(Session &p_session, godot::RenderingDevice *p_rd, uint32_t p_width, uint32_t p_height, uint32_t p_layers);
	// The caller makes sure the GPU no longer uses the images (wait_queue_idle).
	void destroy();

	bool acquire();
	bool release();

	bool is_valid() const { return handle != XR_NULL_HANDLE; }
	bool is_acquired() const { return acquired; }
	godot::RID get_current_texture() const;
	XrSwapchain get_handle() const { return handle; }
	uint32_t get_width() const { return width; }
	uint32_t get_height() const { return height; }
	uint32_t get_layers() const { return layers; }

private:
	XrSwapchain handle = XR_NULL_HANDLE;
	godot::RenderingDevice *rd = nullptr;
	std::vector<godot::RID> textures;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t layers = 0;
	uint32_t current = 0;
	uint32_t pending_index = 0;
	bool acquired = false; // waited on: Godot may render into it
	bool waiting = false; // acquired from the runtime, its wait not done yet

	PFN_xrDestroySwapchain xrDestroySwapchain_ = nullptr;
	PFN_xrAcquireSwapchainImage xrAcquireSwapchainImage_ = nullptr;
	PFN_xrWaitSwapchainImage xrWaitSwapchainImage_ = nullptr;
	PFN_xrReleaseSwapchainImage xrReleaseSwapchainImage_ = nullptr;
};

// Blocks until everything submitted to the queue so far has finished. Used
// before swapchain images go away, since Godot may still have frames in
// flight that write to them.
void wait_queue_idle(ID3D12Device *p_device, ID3D12CommandQueue *p_queue);

} // namespace dxr
