// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Windows and D3D12 headers plus the XR_KHR_D3D12_enable structs. Include
// this LAST in a .cpp file, after every godot-cpp header (see dxr_common.h).

#pragma once

#include "dxr_common.h"

#include <windows.h>

#include <d3d12.h>

namespace dxr {

// XR_KHR_D3D12_enable structs. Declared here instead of pulling in
// openxr_platform.h, whose D3D12 section needs the exact header version that
// matches the vendored openxr.h. The layouts are fixed by the spec.
struct GraphicsBindingD3D12 {
	XrStructureType type; // XR_TYPE_GRAPHICS_BINDING_D3D12_KHR
	const void *next;
	ID3D12Device *device;
	ID3D12CommandQueue *queue;
};

struct GraphicsRequirementsD3D12 {
	XrStructureType type; // XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR
	void *next;
	LUID adapterLuid;
	D3D_FEATURE_LEVEL minFeatureLevel;
};

struct SwapchainImageD3D12 {
	XrStructureType type; // XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR
	void *next;
	ID3D12Resource *texture;
};

typedef XrResult(XRAPI_PTR *PFN_xrGetD3D12GraphicsRequirementsKHR)(
		XrInstance instance, XrSystemId systemId, GraphicsRequirementsD3D12 *graphicsRequirements);

// LUID packed into 64 bits, so headers need no Windows types.
inline uint64_t pack_luid(const LUID &p_luid) {
	return (uint64_t)p_luid.LowPart | ((uint64_t)(uint32_t)p_luid.HighPart << 32);
}

} // namespace dxr
