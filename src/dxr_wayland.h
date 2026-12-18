// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The game's own Wayland window, for XR_DXR_wayland_surface_binding.
//
// Under Wayland the runtime would otherwise open a window of its own, next to
// the game's. To weave into the game window instead, the plugin needs Godot's
// wl_display and the window's wl_surface when Godot's OpenXR module creates
// the session. That happens at the module's SCENE level, before Godot makes
// its DisplayServer reachable from an extension, so the plugin cannot ask
// Godot for them (DisplayServer.window_get_native_handle comes too late).
//
// A Vulkan layer finds them instead, as the Unity plugin does. Right after
// Godot's OpenXR module creates its instance (the runtime makes its own Vulkan
// device there), and before Godot creates its DisplayServer with its Vulkan
// instance and window, the plugin writes a layer manifest that points at this
// library and enables the layer through the environment: VK_ADD_LAYER_PATH
// (Vulkan loader 1.3.207 or later, which keeps the loader's own layer folders)
// or VK_LAYER_PATH with those folders after ours (older loaders; and in front
// of a VK_LAYER_PATH already set, which the loader then searches alone), and
// VK_INSTANCE_LAYERS. Godot's instance then carries the layer, which records
// the wl_display + wl_surface of the window surface Godot makes, and the size
// of its swapchain on that surface. The environment is restored and the
// manifest removed as soon as the window is found, and at the latest when the
// session is created, so the runtime's later Vulkan instances never load the
// layer. Everything else passes straight through.
//
// Only when Godot is going to run on Wayland (--display-driver wayland, the
// project's display driver, or no X display to fall back on), in a game that
// is not embedded in the editor's Game tab, and the runtime offers
// XR_DXR_wayland_surface_binding spec 2. DXR_GODOT_NO_WAYLAND_WEAVE=1 turns it
// off: the runtime then opens its own window, as before.
//
// Desktop Linux only; elsewhere these do nothing.

#pragma once

#include <cstdint>

namespace dxr {

// Whether the plugin is to put the 3D image into the game's Wayland window
// (the conditions above, except the runtime's). Reads the command line and
// the project settings: from the OpenXR instance's creation on.
bool wayland_window_capture_wanted();

// When the OpenXR instance is created, before Godot's DisplayServer. Logs
// what it did.
void arm_wayland_window_capture();

// Restores the environment and removes the manifest, if still armed.
void disarm_wayland_window_capture(const char *p_why);

// The layer was armed in this process (stays true once it was).
bool wayland_window_capture_armed();

// Godot's wl_display and the main window's wl_surface, as the layer saw them
// (false until Godot made its window surface).
bool wayland_game_window(void *&r_display, void *&r_surface);

// The size of Godot's swapchain on that window, in buffer pixels (Godot
// sizes it to the window's device pixels; 0 x 0 until it made one).
void wayland_game_window_size(uint32_t &r_width, uint32_t &r_height);

} // namespace dxr
