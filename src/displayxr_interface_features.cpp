// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The DisplayXR singleton's script API for the depth-aware cursor, the
// display zone and Local2D layers (declared in displayxr_interface.h). The
// work is in DisplayXRFeatures; this side keeps the requests and reads the
// running path's state.

#include "displayxr_interface.h"

#include "displayxr_openxr.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/core/class_db.hpp>

using namespace godot;

void DisplayXRInterface::bind_feature_methods() {
	ClassDB::bind_method(D_METHOD("set_cursor_depth_enabled", "enabled"), &DisplayXRInterface::set_cursor_depth_enabled);
	ClassDB::bind_method(D_METHOD("is_cursor_depth_enabled"), &DisplayXRInterface::is_cursor_depth_enabled);
	ClassDB::bind_method(D_METHOD("set_cursor_depth_source", "source"), &DisplayXRInterface::set_cursor_depth_source);
	ClassDB::bind_method(D_METHOD("get_cursor_depth_source"), &DisplayXRInterface::get_cursor_depth_source);
	ClassDB::bind_method(D_METHOD("set_cursor_depth_hit_point", "world_point"), &DisplayXRInterface::set_cursor_depth_hit_point);
	ClassDB::bind_method(D_METHOD("clear_cursor_depth_hit_point"), &DisplayXRInterface::clear_cursor_depth_hit_point);
	ClassDB::bind_method(D_METHOD("get_cursor_depth_footprint_rays"), &DisplayXRInterface::get_cursor_depth_footprint_rays);
	ClassDB::bind_method(D_METHOD("get_cursor_depth_state"), &DisplayXRInterface::get_cursor_depth_state);
	ClassDB::bind_method(D_METHOD("set_display_zone", "rect", "feather"), &DisplayXRInterface::set_display_zone, DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("clear_display_zone"), &DisplayXRInterface::clear_display_zone);
	ClassDB::bind_method(D_METHOD("get_display_zone"), &DisplayXRInterface::get_display_zone);
	ClassDB::bind_method(D_METHOD("is_display_zone_active"), &DisplayXRInterface::is_display_zone_active);

	ADD_SIGNAL(MethodInfo("cursor_depth_shown_changed", PropertyInfo(Variant::BOOL, "shown")));

	BIND_ENUM_CONSTANT(CURSOR_DEPTH_SOURCE_AUTO);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_SOURCE_MEASURED);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_SOURCE_PHYSICS);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_OFF);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_UNSUPPORTED);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_IDLE);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_ON_GLASS);
	BIND_ENUM_CONSTANT(CURSOR_DEPTH_LIFTED);
}

const DisplayXRFeatures &DisplayXRInterface::active_features() const {
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->get_features() : features;
}

void DisplayXRInterface::set_cursor_depth_enabled(bool p_enabled) {
	DisplayXRFeatures::requests().cursor_enabled = p_enabled;
}

bool DisplayXRInterface::is_cursor_depth_enabled() const {
	return DisplayXRFeatures::requests().cursor_enabled;
}

void DisplayXRInterface::set_cursor_depth_source(CursorDepthSource p_source) {
	ERR_FAIL_COND(p_source < CURSOR_DEPTH_SOURCE_AUTO || p_source > CURSOR_DEPTH_SOURCE_PHYSICS);
	DisplayXRFeatures::requests().cursor_source = (int)p_source;
}

DisplayXRInterface::CursorDepthSource DisplayXRInterface::get_cursor_depth_source() const {
	return (CursorDepthSource)DisplayXRFeatures::requests().cursor_source;
}

void DisplayXRInterface::set_cursor_depth_hit_point(const Vector3 &p_world_point) {
	DisplayXRFeatures::Requests &r = DisplayXRFeatures::requests();
	r.hit_point_set = true;
	r.hit_point_has_content = true;
	r.hit_point = p_world_point;
	r.hit_point_frame = Engine::get_singleton()->get_process_frames();
}

void DisplayXRInterface::clear_cursor_depth_hit_point() {
	DisplayXRFeatures::Requests &r = DisplayXRFeatures::requests();
	r.hit_point_set = true;
	r.hit_point_has_content = false;
	r.hit_point_frame = Engine::get_singleton()->get_process_frames();
}

PackedVector3Array DisplayXRInterface::get_cursor_depth_footprint_rays() const {
	return initialized ? active_features().get_footprint_rays() : PackedVector3Array();
}

DisplayXRInterface::CursorDepthState DisplayXRInterface::get_cursor_depth_state() const {
	if (!DisplayXRFeatures::requests().cursor_enabled) {
		return CURSOR_DEPTH_OFF;
	}
	if (!initialized || !is_session_running()) {
		return CURSOR_DEPTH_UNSUPPORTED;
	}
	const DisplayXRFeatures::CursorState state = active_features().get_cursor_state();
	return state == DisplayXRFeatures::CURSOR_OFF ? CURSOR_DEPTH_IDLE : (CursorDepthState)state;
}

void DisplayXRInterface::set_display_zone(const Rect2 &p_rect, float p_feather) {
	ERR_FAIL_COND_MSG(p_rect.size.x <= 0.0f || p_rect.size.y <= 0.0f, "The display zone needs a size; clear_display_zone() turns it off.");
	DisplayXRFeatures::Requests &r = DisplayXRFeatures::requests();
	r.zone_wanted = true;
	r.zone_rect = p_rect;
	r.zone_feather = p_feather > 0.0f ? p_feather : 0.0f;
}

void DisplayXRInterface::clear_display_zone() {
	DisplayXRFeatures::Requests &r = DisplayXRFeatures::requests();
	r.zone_wanted = false;
	r.zone_rect = Rect2();
	r.zone_feather = 0.0f;
}

Rect2 DisplayXRInterface::get_display_zone() const {
	const DisplayXRFeatures::Requests &r = DisplayXRFeatures::requests();
	return r.zone_wanted ? r.zone_rect : Rect2();
}

bool DisplayXRInterface::is_display_zone_active() const {
	return initialized && active_features().is_zone_active();
}

bool DisplayXRInterface::get_view_canvas(Rect2 &r_rect) const {
	if (!is_display_zone_active()) {
		return false;
	}
	r_rect = active_features().get_zone_canvas();
	return r_rect.has_area();
}

bool DisplayXRInterface::are_local_2d_layers_active() const {
	if (!are_window_layers_active()) {
		return false;
	}
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->can_draw_local_2d_layers() : features.has_local_2d();
}
