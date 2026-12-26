// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The window the runtime presents the woven image into.
//
// Godot presents its own swapchain to the game window, so the runtime cannot
// present to that window too (DXGI allows one swapchain per HWND; on X11 two
// presenters fight over one surface and nothing shows). Like the Unity and
// Unreal plugins, we bind a child window that covers the game window's client
// area and never takes input:
//
//   Windows  a WS_CHILD window that answers HTTRANSPARENT, so the mouse goes
//            to the game window; input the runtime posts to it is passed on
//            (dxr_overlay_win32.cpp)
//   X11      a child window that selects no events, so X delivers them to
//            the game window (dxr_overlay_x11.cpp); it is made unmapped,
//            since the server would show it before the runtime presents
//   macOS    an NSView with its own CAMetalLayer over Godot's content view;
//            hitTest: returns nil, so the mouse goes to Godot's view
//            (dxr_overlay_cocoa.mm)
//
// Elsewhere there is no child window, and the runtime opens its own.

#pragma once

#include <cstdint>

namespace dxr {

class OverlayWindow {
public:
	~OverlayWindow() { destroy(); }

	// Makes the child window in p_parent, the game window (an HWND on
	// Windows, where the own session passes Godot's window; an X11 Window;
	// an NSWindow on macOS).
	bool create(void *p_parent);

	// Finds this process's game window without Godot's DisplayServer (which
	// an extension cannot reach at OpenXR session creation) and makes the
	// child window in it.
	bool create_in_game_window();

	// Shows the child window while a session presents into it, and hides it
	// otherwise, so the game's own image shows when no session runs. A child
	// window is made hidden on Windows and X11, shown on macOS; the OpenXR
	// module path hides it until the session exists.
	void show();
	void hide();

	// For a start over the game's own image: that image stays until
	// uncover(), as the child window is empty then, or holds the last frame
	// from before it was hidden. On Windows and X11 the child window counts as
	// shown meanwhile, so the runtime presents into it and turns the lens on;
	// show_covered() then returns true. Elsewhere it stays hidden.
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
	bool show_covered();
	void uncover();
#else
	bool show_covered() { return false; }
	void uncover() { show(); }
#endif

	void destroy();

	// Keeps the child window over the parent's client area (on Windows,
	// clipped to the monitor when the window covers it, as in fullscreen).
	// Returns its size in physical pixels, or 0 x 0 when there is no child
	// window or the game window is minimized.
	void sync_to_parent(int32_t &r_width, int32_t &r_height);

	// What the window binding extension takes.
	void *get_hwnd() const { return (void *)window; } // Windows
	void *get_x11_display() const { return display; } // X11: an Xlib Display*
	unsigned long get_x11_window() const { return (unsigned long)window; } // X11: a Window (XID)
	void *get_ns_view() const { return (void *)window; } // macOS: an NSView*

private:
	// Unused where there is no child window.
	uintptr_t window = 0; // HWND, X11 Window, or NSView*
	[[maybe_unused]] uintptr_t parent = 0;
	void *display = nullptr; // X11: the plugin's own Xlib connection
	[[maybe_unused]] uint32_t width = 0; // X11: the child's size, to skip resizes that change nothing
	[[maybe_unused]] uint32_t height = 0;
	[[maybe_unused]] bool covered = false; // X11: mapped with an empty shape
};

} // namespace dxr
