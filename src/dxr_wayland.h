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
// A Vulkan layer finds them instead, as the Unity plugin does: at the CORE
// level, before Godot creates its Vulkan instance and window, the plugin
// writes a layer manifest that points at this library and enables it through
// the environment (VK_LAYER_PATH + VK_INSTANCE_LAYERS, which every Vulkan
// loader reads). Godot's instance then carries the layer, which records the
// wl_display + wl_surface of the window surface Godot makes, and the size of
// its swapchain on that surface. The environment is restored and the manifest
// removed as soon as the window is found, and at the latest when the session
// is created, so the runtime's own Vulkan instances never load the layer.
// Everything else passes straight through.
//
// Only armed when Godot is going to run on Wayland (--display-driver wayland,
// the project's display driver, or no X display to fall back on), in a game,
// on Godot's OpenXR module. DXR_GODOT_NO_WAYLAND_WEAVE=1 turns it off: the
// runtime then opens its own window, as before.
//
// Desktop Linux only; elsewhere these do nothing.

#pragma once

#include <cstdint>

namespace dxr {

// At the CORE level. Logs what it did.
void arm_wayland_window_capture();

// Restores the environment and removes the manifest, if still armed.
void disarm_wayland_window_capture(const char *p_why);

// The layer was armed in this process (Godot is expected on Wayland).
bool wayland_window_capture_armed();

// Godot's wl_display and the main window's wl_surface, as the layer saw them
// (false until Godot made its window surface).
bool wayland_game_window(void *&r_display, void *&r_surface);

// The size of Godot's swapchain on that window, in buffer pixels (Godot
// sizes it to the window's device pixels; 0 x 0 until it made one).
void wayland_game_window_size(uint32_t &r_width, uint32_t &r_height);

} // namespace dxr
