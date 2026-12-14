// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_local_2d.h"

#include "displayxr_interface.h"

#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>

namespace godot {

void DisplayXRLocal2D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_rect", "rect"), &DisplayXRLocal2D::set_rect);
	ClassDB::bind_method(D_METHOD("get_rect"), &DisplayXRLocal2D::get_rect);
	ClassDB::bind_method(D_METHOD("get_pixel_rect"), &DisplayXRLocal2D::get_pixel_rect);

	ADD_PROPERTY(PropertyInfo(Variant::RECT2, "rect"), "set_rect", "get_rect");
}

void DisplayXRLocal2D::_validate_property(PropertyInfo &p_property) const {
	// A Local2D layer is flat: no disparity.
	if (p_property.name == StringName("disparity")) {
		p_property.usage = PROPERTY_USAGE_NONE;
	}
}

bool DisplayXRLocal2D::can_layer(const DisplayXRInterface &p_xr) const {
	// Without Local2D layers the canvas still shows over the 3D views, as a
	// window-space layer at no disparity, rather than not at all while its
	// Controls keep taking clicks.
	return p_xr.are_window_layers_active();
}

void DisplayXRLocal2D::get_canvas_region(Rect2 &r_canvas, Vector2i &r_pixels) {
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	flat = xr && xr->are_local_2d_layers_active();
	if (!flat) {
		pixel_rect = Rect2i();
		DisplayXRWindowUI::get_canvas_region(r_canvas, r_pixels);
		return;
	}
	// The rect is in fractions of the window: it holds still while the render
	// size (and with it the main viewport's 2D units) changes, and lines up
	// with Controls anchored at the same fractions.
	const Vector2i window = get_window()->get_size();
	const Rect2 wanted = rect.has_area() ? Rect2(rect.position * Vector2(window), rect.size * Vector2(window)) : Rect2(Vector2(), Vector2(window));
	// The runtime places the layer at whole window pixels: the region is the
	// canvas part that covers exactly those.
	const Vector2i start = Vector2i(wanted.position.round());
	const Vector2i end = Vector2i(wanted.get_end().round());
	pixel_rect = Rect2i(start, end - start).intersection(Rect2i(Point2i(), window));
	const Transform2D to_canvas = tree_viewport->get_screen_transform().affine_inverse();
	if (!pixel_rect.has_area()) {
		r_canvas = Rect2(to_canvas.xform(wanted.position), Vector2(1, 1));
		r_pixels = Vector2i(1, 1);
		return;
	}
	r_canvas = to_canvas.xform(Rect2(pixel_rect));
	r_pixels = Vector2i((Vector2(pixel_rect.size) * resolution_scale).round().max(Vector2(1, 1)));
}

void DisplayXRLocal2D::fill_source(dxr::WindowLayerSource &r_source) const {
	if (!flat) {
		r_source.kind = dxr::WindowLayerSource::WINDOW_SPACE;
		r_source.disparity = 0.0f;
		r_source.rect = Rect2i();
		return;
	}
	r_source.kind = dxr::WindowLayerSource::LOCAL_2D;
	r_source.disparity = 0.0f;
	r_source.rect = pixel_rect;
}

} // namespace godot
