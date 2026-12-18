// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Process-level helpers that do not go through Godot's servers: the command
// line, DPI awareness and the game window. They are usable at the CORE level
// and at OpenXR session creation, before Godot's DisplayServer is reachable
// from an extension.

#pragma once

#include <cstdint>
#include <string>

namespace dxr {

// The value after p_option on the process command line ("--render-thread
// separate" -> "separate"), the last one if it is given twice; empty if it
// is not given. Godot applies some options only after the CORE level, so
// they are read from the process here.
std::string command_line_value(const char *p_option);

// The option p_option is on the process command line (before the game's own
// arguments).
bool command_line_has(const char *p_option);

// Godot's --xr-mode argument: 1 = on, 0 = off, -1 = not given (or "default").
int xr_mode_argument();

// Godot renders on a separate thread (--render-thread separate, or the
// project setting with its feature overrides). The plugin's frame hooks
// expect one thread.
bool is_render_thread_separate();

// Godot's screen index of the monitor holding the desktop point p_x, p_y in
// the runtime's desktop space, -1 if none (and on other platforms).
// Windows: physical virtual-desktop pixels, in EnumDisplayMonitors order as
// Godot counts monitors, looked up per-monitor DPI aware (thread scope), so it
// holds whatever DPI awareness the process ended up with. macOS: CoreGraphics
// global display points, in [NSScreen screens] order as Godot counts screens.
int screen_at_desktop_point(int32_t p_x, int32_t p_y);

// Points the runtime's D3D adapter choice at the adapter of p_luid (a packed
// LUID) with DXR_D3D_FORCE_GPU=<DXGI adapter index>, which the runtime reads
// with getenv() when asked for its graphics requirements. Call before the
// runtime DLL loads. Does nothing with one hardware adapter, or when
// DXR_D3D_FORCE_GPU is already set (a launcher's or a developer's choice).
void steer_runtime_to_adapter(uint64_t p_luid);

// Makes the process per-monitor DPI aware (V2). Godot makes itself only
// system DPI aware, so on a monitor whose scale differs from the primary's,
// Windows draws the game window at another size and stretches it. A stretched
// weave no longer lines up with the display's lenses. Must run before Godot
// creates its window; Godot's own later call then has no effect.
// Returns true when the process is per-monitor aware afterwards.
bool make_process_per_monitor_dpi_aware();

// The game's main window (an HWND), found without Godot's DisplayServer.
// Null if not found, and off Windows (on X11 the child window finds Godot's
// window itself).
void *find_game_window();

// Where the platform keeps the user's pictures (Windows: the Pictures known
// folder), empty if unknown.
std::string pictures_folder();

// Linux (not Android): loads the system's libstdc++ into the process's global
// scope, before Godot's OpenXR module loads the runtime. Godot's official
// Linux builds and this plugin link libstdc++ statically, so the system's
// copy otherwise first arrives with the runtime. A display plug-in of the
// runtime loads a library that writes to C++ streams while it loads, and the
// game crashed there in that case; with the system's libstdc++ already global
// (as LD_PRELOAD=libstdc++.so.6 makes it) it did not.
// DXR_GODOT_NO_LIBSTDCXX_PRELOAD=1 turns it off. Logs what it did; does
// nothing elsewhere.
void load_system_libstdcxx();

} // namespace dxr
