// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_window_ui.h"

#include "displayxr_interface.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <algorithm>

namespace godot {

void DisplayXRWindowUI::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_disparity", "disparity"), &DisplayXRWindowUI::set_disparity);
	ClassDB::bind_method(D_METHOD("get_disparity"), &DisplayXRWindowUI::get_disparity);
	ClassDB::bind_method(D_METHOD("set_resolution_scale", "scale"), &DisplayXRWindowUI::set_resolution_scale);
	ClassDB::bind_method(D_METHOD("get_resolution_scale"), &DisplayXRWindowUI::get_resolution_scale);
	ClassDB::bind_method(D_METHOD("is_layered"), &DisplayXRWindowUI::is_layered);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "disparity", PROPERTY_HINT_RANGE, "-0.05,0.05,0.0005,or_less,or_greater"), "set_disparity", "get_disparity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "resolution_scale", PROPERTY_HINT_RANGE, "0.25,1,0.05"), "set_resolution_scale", "get_resolution_scale");
}

DisplayXRWindowUI::DisplayXRWindowUI() {
	viewport = memnew(SubViewport);
	viewport->set_name("DisplayXRWindowUIViewport");
	viewport->set_transparent_background(true);
	viewport->set_disable_3d(true);
	viewport->set_use_hdr_2d(false);
	viewport->set_disable_input(true); // input stays with the main viewport
	viewport->set_update_mode(SubViewport::UPDATE_DISABLED);
	viewport->set_size_2d_override_stretch(true);
	add_child(viewport, false, INTERNAL_MODE_FRONT);
	// The render target's own texture, not ViewportTexture's proxy: on the
	// Compatibility renderer a proxy keeps the GL name it was made with (none
	// before the first resize).
	viewport_texture = RenderingServer::get_singleton()->viewport_get_texture(viewport->get_viewport_rid());
}

void DisplayXRWindowUI::set_resolution_scale(float p_scale) {
	resolution_scale = std::clamp(p_scale, 0.1f, 1.0f);
}

void DisplayXRWindowUI::_notification(int p_what) {
	if (Engine::get_singleton()->is_editor_hint()) {
		return; // the editor shows it as a plain CanvasLayer
	}
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE:
			tree_viewport = get_viewport();
			if (DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
				xr->add_window_ui(this);
			}
			set_process_internal(true);
			break;
		case NOTIFICATION_EXIT_TREE:
			// Runs before CanvasLayer's own exit, which unbinds the viewport it
			// was given at tree entry: hand that one back first.
			if (DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
				xr->remove_window_ui(this);
			}
			set_layered(false);
			tree_viewport = nullptr;
			break;
		case NOTIFICATION_INTERNAL_PROCESS:
			update_layering();
			break;
		default:
			break;
	}
}

bool DisplayXRWindowUI::can_layer(const DisplayXRInterface &p_xr) const {
	return p_xr.are_window_layers_active();
}

void DisplayXRWindowUI::update_layering() {
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	const bool want = xr && can_layer(*xr);
	if (want != layered) {
		set_layered(want);
	} else if (layered) {
		update_viewport_size(false);
	}
}

void DisplayXRWindowUI::set_layered(bool p_layered) {
	if (p_layered == layered || !tree_viewport) {
		return;
	}
	layered = p_layered;
	if (layered) {
		// The canvas renders as in the main viewport, at window pixels.
		viewport->set_default_canvas_item_texture_filter(tree_viewport->get_default_canvas_item_texture_filter());
		viewport->set_default_canvas_item_texture_repeat(tree_viewport->get_default_canvas_item_texture_repeat());
		viewport->set_msaa_2d(tree_viewport->get_msaa_2d());
		viewport->set_snap_2d_transforms_to_pixel(tree_viewport->is_snap_2d_transforms_to_pixel_enabled());
		viewport->set_snap_2d_vertices_to_pixel(tree_viewport->is_snap_2d_vertices_to_pixel_enabled());
		update_viewport_size(true);
	}
	// Not nullptr: CanvasLayer refuses it, and back on the tree's viewport is
	// the same as no custom viewport.
	set_custom_viewport(layered ? (Viewport *)viewport : tree_viewport);
	viewport->set_update_mode(layered ? SubViewport::UPDATE_ALWAYS : SubViewport::UPDATE_DISABLED);
}

void DisplayXRWindowUI::get_canvas_region(Rect2 &r_canvas, Vector2i &r_pixels) {
	// The whole canvas, at the window's pixel size.
	r_canvas = Rect2(Vector2(), tree_viewport->get_visible_rect().size);
	r_pixels = Vector2i((Vector2(get_window()->get_size()) * resolution_scale).round().max(Vector2(1, 1)));
}

void DisplayXRWindowUI::fill_source(dxr::WindowLayerSource &r_source) const {
	r_source.kind = dxr::WindowLayerSource::WINDOW_SPACE;
	r_source.disparity = disparity;
	r_source.rect = Rect2i();
}

void DisplayXRWindowUI::update_viewport_size(bool p_now) {
	// Controls lay out in the main viewport's units (they belong to it), and
	// the image is drawn at the window's pixel size.
	Rect2 canvas;
	Vector2i pixels;
	get_canvas_region(canvas, pixels);
	const Vector2i logical(canvas.size.round().max(Vector2(1, 1)));
	if (viewport->get_size_2d_override() != logical) {
		viewport->set_size_2d_override(logical);
	}
	// The region's corner at the image's; the scale undoes the rounding of
	// the override, so the region fills the image exactly. Identity for the
	// whole canvas.
	const Vector2 fit(canvas.size.x > 0.0f ? logical.x / canvas.size.x : 1.0f, canvas.size.y > 0.0f ? logical.y / canvas.size.y : 1.0f);
	const Transform2D canvas_transform = Transform2D(0.0f, -canvas.position).scaled(fit);
	if (viewport->get_global_canvas_transform() != canvas_transform) {
		viewport->set_global_canvas_transform(canvas_transform);
	}
	if (pixels == viewport->get_size()) {
		pending_frames = 0;
		return;
	}
	if (pixels != pending_size) {
		pending_size = pixels;
		pending_frames = 0;
	}
	if (p_now || ++pending_frames >= STABLE_FRAMES) {
		viewport->set_size(pixels);
		pending_frames = 0;
	}
}

bool DisplayXRWindowUI::get_layer_source(dxr::WindowLayerSource &r_source) const {
	if (!layered || !is_visible()) {
		return false;
	}
	r_source.id = get_instance_id();
	r_source.texture = viewport_texture;
	r_source.size = viewport->get_size();
	r_source.order = get_layer();
	fill_source(r_source);
	return true;
}

} // namespace godot
