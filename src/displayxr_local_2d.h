// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRLocal2D: a CanvasLayer whose canvas, inside `rect` (fractions of
// the window), is shown flat (2D) over the 3D window while DisplayXR runs: an
// XR_DXR_local_3d_zone Local2D layer. The runtime composites it after the
// weave at the rect's window pixels; a display that can switch part of its
// lens is 2D under it (the 3D views show through where the canvas is
// transparent).
//
// Like DisplayXRWindowUI, the canvas is drawn into an internal SubViewport
// (only the rect's part of it) and the node stays in the main viewport, so
// its Controls get input as in any CanvasLayer. With a runtime without
// Local2D layers it is a window-space layer at no disparity; without
// DisplayXR, an ordinary CanvasLayer.

#pragma once

#include "displayxr_window_ui.h"

namespace godot {

class DisplayXRLocal2D : public DisplayXRWindowUI {
	GDCLASS(DisplayXRLocal2D, DisplayXRWindowUI);

public:
	// In fractions of the game window (0..1, as Controls' anchors); an empty
	// rect is the whole window.
	void set_rect(const Rect2 &p_rect) { rect = p_rect; }
	Rect2 get_rect() const { return rect; }
	// Where the layer is this frame, in the game window's client pixels
	// (empty while it is not a Local2D layer).
	Rect2i get_pixel_rect() const { return is_layered() ? pixel_rect : Rect2i(); }

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

	bool can_layer(const DisplayXRInterface &p_xr) const override;
	void get_canvas_region(Rect2 &r_canvas, Vector2i &r_pixels) override;
	void fill_source(dxr::WindowLayerSource &r_source) const override;

private:
	Rect2 rect;
	Rect2i pixel_rect;
	bool flat = false; // a Local2D layer; else window-space at no disparity
};

} // namespace godot
