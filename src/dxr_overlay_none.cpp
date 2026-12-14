// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Platforms without a child window: the runtime opens its own window.

#if !defined(_WIN32) && !defined(__APPLE__) && !(defined(__linux__) && !defined(__ANDROID__))

#include "dxr_overlay_window.h"

namespace dxr {

bool OverlayWindow::create(void *) {
	return false;
}

bool OverlayWindow::create_in_game_window() {
	return false;
}

void OverlayWindow::show() {}

void OverlayWindow::hide() {}

void OverlayWindow::destroy() {}

void OverlayWindow::sync_to_parent(int32_t &r_width, int32_t &r_height) {
	r_width = 0;
	r_height = 0;
}

} // namespace dxr

#endif
