// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Loads the DisplayXR OpenXR runtime DLL directly, without the Khronos loader.
//
// Same choice as the Unreal plugin (its ADR-001): going through
// openxr_loader.dll routes a desktop app to the runtime's IPC client, while
// loading the runtime DLL and negotiating with it gives the in-process
// compositor, which weaves straight from the engine's own D3D12 device.

#pragma once

#include "dxr_common.h"

#include <godot_cpp/variant/string.hpp>

namespace dxr {

class Runtime {
public:
	// Finds the active runtime (XR_RUNTIME_JSON, else the registry's
	// ActiveRuntime), loads it and resolves xrGetInstanceProcAddr. Once
	// loaded, the DLL stays loaded until the process exits, also after a fall
	// back to 2D: its in-process compositor can leave threads and window
	// subclasses behind, which an unload would pull the code from under. A
	// later load() reuses it.
	bool load();

	bool is_loaded() const { return get_instance_proc_addr != nullptr; }
	PFN_xrGetInstanceProcAddr get_proc_addr_func() const { return get_instance_proc_addr; }
	const godot::String &get_library_path() const { return library_path; }

	// The active OpenXR runtime is DisplayXR and its library is on disk.
	// Loads nothing and starts nothing.
	static bool probe();

private:
	// Only for a DLL that could not be used (no OpenXR entry point).
	void unload();

	static godot::String find_manifest();
	// The runtime's name and library (absolute) from its manifest.
	static bool read_manifest(const godot::String &p_manifest, godot::String &r_name, godot::String &r_library, bool p_quiet);

	void *module = nullptr;
	PFN_xrGetInstanceProcAddr get_instance_proc_addr = nullptr;
	godot::String manifest_path;
	godot::String library_path;
};

} // namespace dxr
