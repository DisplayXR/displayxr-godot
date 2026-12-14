// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Process-level helpers that do not go through Godot's servers: the command
// line and the runtime's GPU choice.

#pragma once

#include <cstdint>
#include <string>

namespace dxr {

// The value after p_option on the process command line ("--render-thread
// separate" -> "separate"), the last one if it is given twice; empty if it
// is not given. Godot's OS::get_cmdline_args() leaves out the options Godot
// consumes itself, so they are read from the process here.
std::string command_line_value(const char *p_option);

// Godot renders on a separate thread (--render-thread separate, or the
// project setting with its feature overrides). The plugin's frame hooks
// expect one thread.
bool is_render_thread_separate();

// Points the runtime's D3D adapter choice at the adapter of p_luid (a packed
// LUID) with DXR_D3D_FORCE_GPU=<DXGI adapter index>, which the runtime reads
// with getenv() when asked for its graphics requirements. Call before the
// runtime DLL loads. Does nothing with one hardware adapter, or when
// DXR_D3D_FORCE_GPU is already set (a launcher's or a developer's choice).
void steer_runtime_to_adapter(uint64_t p_luid);

} // namespace dxr
