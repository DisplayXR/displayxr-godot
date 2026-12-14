// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRWindowUI: a CanvasLayer that stays visible while DisplayXR shows
// 3D. Godot draws no 2D canvas into a stereo (multiview) viewport, so a plain
// CanvasLayer disappears in 3D.
//
// While DisplayXR runs, the layer's canvas goes to an internal SubViewport
// (CanvasLayer.custom_viewport) at the window's pixel size; the runtime
// composites that image over the 3D views as a window-space layer, at the
// node's disparity (dxr_window_layers.h). The node itself stays in the main
// viewport, so its Controls get input exactly as in any CanvasLayer. Without
// DisplayXR it is an ordinary CanvasLayer.
//
// DisplayXRLocal2D (displayxr_local_2d.h) is the same node for a rect of the
// window, drawn flat as a Local2D layer.

#pragma once

#include "dxr_window_layers.h"

#include <godot_cpp/classes/canvas_layer.hpp>
#include <godot_cpp/classes/sub_viewport.hpp>
#include <godot_cpp/classes/viewport.hpp>

namespace godot {

class DisplayXRInterface;

class DisplayXRWindowUI : public CanvasLayer {
	GDCLASS(DisplayXRWindowUI, CanvasLayer);

public:
	DisplayXRWindowUI();

	void set_disparity(float p_disparity) { disparity = p_disparity; }
	float get_disparity() const { return disparity; }
	void set_resolution_scale(float p_scale);
	float get_resolution_scale() const { return resolution_scale; }
	// True while the canvas is shown through a DisplayXR window layer.
	bool is_layered() const { return layered; }

	// For DisplayXRInterface, each frame: false while not layered.
	bool get_layer_source(dxr::WindowLayerSource &r_source) const;

protected:
	static void _bind_methods();
	void _notification(int p_what);

	// What DisplayXRLocal2D changes.
	// The layer can be drawn now.
	virtual bool can_layer(const DisplayXRInterface &p_xr) const;
	// The part of the canvas the image shows (tree viewport units) and the
	// image's size in pixels. Called each frame while layered.
	virtual void get_canvas_region(Rect2 &r_canvas, Vector2i &r_pixels);
	// The layer's kind and placement.
	virtual void fill_source(dxr::WindowLayerSource &r_source) const;

	Viewport *tree_viewport = nullptr; // the one the layer is in, from the tree
	float resolution_scale = 1.0f;

private:
	void update_layering();
	void set_layered(bool p_layered);
	void update_viewport_size(bool p_now);

	SubViewport *viewport = nullptr; // ours, while layered
	RID viewport_texture;
	bool layered = false;
	float disparity = 0.0f;

	// A new window size is applied once it has held for a few frames, so a
	// window drag does not reallocate the viewport and the layer every frame.
	static constexpr int STABLE_FRAMES = 3;
	Vector2i pending_size;
	int pending_frames = 0;
};

} // namespace godot
