// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The window the runtime presents the woven image into.
//
// Godot presents its own swapchain to the game window, and DXGI allows one
// swapchain per HWND, so the runtime cannot present to the game window
// itself. Like the Unity and Unreal plugins, we bind a WS_CHILD window that
// covers the game window's client area. It never takes the mouse
// (HTTRANSPARENT), and input the runtime posts to it is passed on to the game
// window.

#pragma once

#include <cstdint>

namespace dxr {

// Makes the process per-monitor DPI aware (V2). Godot makes itself only
// system DPI aware, so on a monitor whose scale differs from the primary's,
// Windows draws the game window at another size and stretches it. A stretched
// weave no longer lines up with the display's lenses. Must run before Godot
// creates its window; Godot's own later call then has no effect.
// Returns true when the process is per-monitor aware afterwards.
bool make_process_per_monitor_dpi_aware();

class OverlayWindow {
public:
	~OverlayWindow() { destroy(); }

	bool create(void *p_parent_hwnd);
	void destroy();

	// Keeps the overlay over the parent's client area (clipped to the monitor
	// when the window covers it, as in fullscreen). Returns the overlay size
	// in physical pixels, or 0 x 0 when the window is minimized.
	void sync_to_parent(int32_t &r_width, int32_t &r_height);

	void *get_hwnd() const { return hwnd; }
	void *get_parent_hwnd() const { return parent; }

private:
	void *hwnd = nullptr;
	void *parent = nullptr;
};

} // namespace dxr
