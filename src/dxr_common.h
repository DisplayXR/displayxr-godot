// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Shared includes and helpers for the DisplayXR Godot plugin.

#pragma once

#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif

#include <openxr/openxr.h>

#include <openxr/XR_DXR_atlas_capture.h>
#include <openxr/XR_DXR_cocoa_window_binding.h>
#include <openxr/XR_DXR_display_info.h>
#include <openxr/XR_DXR_view_rig.h>
#include <openxr/XR_DXR_win32_window_binding.h>
#include <openxr/XR_DXR_wayland_surface_binding.h>
#include <openxr/XR_DXR_xlib_window_binding.h>

#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <cstdint>

// D3D12 types are only forward-declared here. <windows.h> defines macros
// (CONNECT_DEFERRED, ...) that break godot-cpp headers included after it, so
// Windows headers come in through dxr_d3d12.h, last, in .cpp files only.
struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Resource;

namespace dxr {

// Log lines all start with "DisplayXR:" so they are easy to find in the
// Godot output and in a player's stdout.
template <typename... Args>
inline void log_info(const godot::Variant &p_first, const Args &...p_args) {
	godot::UtilityFunctions::print("DisplayXR: ", p_first, p_args...);
}

template <typename... Args>
inline void log_warn(const godot::Variant &p_first, const Args &...p_args) {
	godot::UtilityFunctions::push_warning("DisplayXR: ", p_first, p_args...);
}

template <typename... Args>
inline void log_error(const godot::Variant &p_first, const Args &...p_args) {
	godot::UtilityFunctions::push_error("DisplayXR: ", p_first, p_args...);
}

// Name of an XrResult for logs. Only the codes that show up in practice.
const char *result_name(XrResult p_result);

// "XR_ERROR_SESSION_LOST (-17)" for logs.
inline godot::String xr_str(XrResult p_result) {
	return godot::String(result_name(p_result)) + " (" + godot::String::num_int64((int64_t)p_result) + ")";
}


} // namespace dxr
