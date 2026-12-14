// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_rig.h"

#include "displayxr_interface.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <cmath>

using namespace godot;

// ---------------------------------------------------------------------------
// DisplayXRRig
// ---------------------------------------------------------------------------

void DisplayXRRig::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_auto_start", "enabled"), &DisplayXRRig::set_auto_start);
	ClassDB::bind_method(D_METHOD("get_auto_start"), &DisplayXRRig::get_auto_start);
	ClassDB::bind_method(D_METHOD("set_ipd_factor", "value"), &DisplayXRRig::set_ipd_factor);
	ClassDB::bind_method(D_METHOD("get_ipd_factor"), &DisplayXRRig::get_ipd_factor);
	ClassDB::bind_method(D_METHOD("set_parallax_factor", "value"), &DisplayXRRig::set_parallax_factor);
	ClassDB::bind_method(D_METHOD("get_parallax_factor"), &DisplayXRRig::get_parallax_factor);
	ClassDB::bind_method(D_METHOD("start"), &DisplayXRRig::start);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_start"), "set_auto_start", "get_auto_start");
	ADD_GROUP("Stereo", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ipd_factor", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater"), "set_ipd_factor", "get_ipd_factor");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "parallax_factor", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater"), "set_parallax_factor", "get_parallax_factor");
}

void DisplayXRRig::_ready() {
	if (Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	// XR cameras must keep updating while the game is paused.
	set_process_mode(PROCESS_MODE_ALWAYS);
	set_process(true);
	apply_fallback_projection();
	if (auto_start) {
		start();
	}
}

void DisplayXRRig::apply_fallback_projection() {
	// XRCamera3D never sets a projection of its own (XR supplies it), so as
	// a plain 2D camera it needs one set here.
	RenderingServer::get_singleton()->camera_set_perspective(get_camera_rid(), get_fallback_fov(), get_near(), get_far());
}

bool DisplayXRRig::start() {
	DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr) {
		return false;
	}
	if (!xr->is_initialized() && !xr->initialize()) {
		xr_active = false;
		apply_fallback_projection();
		return false;
	}
	make_current();
	Viewport *viewport = get_viewport();
	if (!viewport->is_using_xr()) {
		viewport->set_use_xr(true);
		enabled_viewport_xr = true;
	}
	xr_active = true;
	// Before the next frame's views are located: node _process runs after
	// the XR server's.
	push_rig(xr);
	return true;
}

void DisplayXRRig::push_rig(DisplayXRInterface *p_xr) const {
	dxr::RigParams params;
	params.ipd_factor = ipd_factor;
	params.parallax_factor = parallax_factor;
	fill_rig(params);
	p_xr->set_rig(params);
}

void DisplayXRRig::_process(double p_delta) {
	if (Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr) {
		return;
	}
	if (xr_active && !xr->is_initialized()) {
		// DisplayXR stopped (a fallback to 2D): render as a normal camera.
		xr_active = false;
		// A rig in a SubViewport: the interface only resets the main viewport.
		if (enabled_viewport_xr) {
			enabled_viewport_xr = false;
			get_viewport()->set_use_xr(false);
		}
	}
	if (!xr_active) {
		apply_fallback_projection();
		return;
	}
	if (is_current()) {
		push_rig(xr);
	}
}

// ---------------------------------------------------------------------------
// DisplayXRCamera
// ---------------------------------------------------------------------------

void DisplayXRCamera::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_convergence_distance", "distance"), &DisplayXRCamera::set_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_convergence_distance"), &DisplayXRCamera::get_convergence_distance);
	ClassDB::bind_method(D_METHOD("set_vertical_fov", "degrees"), &DisplayXRCamera::set_vertical_fov);
	ClassDB::bind_method(D_METHOD("get_vertical_fov"), &DisplayXRCamera::get_vertical_fov);
	ClassDB::bind_method(D_METHOD("set_scale_depth_with_convergence", "enabled"), &DisplayXRCamera::set_scale_depth_with_convergence);
	ClassDB::bind_method(D_METHOD("get_scale_depth_with_convergence"), &DisplayXRCamera::get_scale_depth_with_convergence);

	ADD_GROUP("Camera Rig", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "convergence_distance", PROPERTY_HINT_RANGE, "0,100,0.01,or_greater,suffix:m"), "set_convergence_distance", "get_convergence_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "vertical_fov", PROPERTY_HINT_RANGE, "1,179,0.1,degrees"), "set_vertical_fov", "get_vertical_fov");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "scale_depth_with_convergence"), "set_scale_depth_with_convergence", "get_scale_depth_with_convergence");
}

void DisplayXRCamera::set_convergence_distance(float p_value) {
	convergence_distance = p_value < 0.0f ? 0.0f : p_value;
}

void DisplayXRCamera::set_vertical_fov(float p_degrees) {
	vertical_fov = p_degrees < 1.0f ? 1.0f : (p_degrees > 179.0f ? 179.0f : p_degrees);
}

void DisplayXRCamera::fill_rig(dxr::RigParams &r_rig) const {
	r_rig.camera_centric = true;
	r_rig.convergence_diopters = convergence_distance > 0.0f ? 1.0f / convergence_distance : 0.0f;
	r_rig.vertical_fov = vertical_fov * (float)(Math::PI / 180.0);
	r_rig.scale_depth_with_convergence = scale_depth_with_convergence;
}

// ---------------------------------------------------------------------------
// DisplayXRDisplay
// ---------------------------------------------------------------------------

void DisplayXRDisplay::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_virtual_display_height", "height"), &DisplayXRDisplay::set_virtual_display_height);
	ClassDB::bind_method(D_METHOD("get_virtual_display_height"), &DisplayXRDisplay::get_virtual_display_height);
	ClassDB::bind_method(D_METHOD("set_perspective_factor", "value"), &DisplayXRDisplay::set_perspective_factor);
	ClassDB::bind_method(D_METHOD("get_perspective_factor"), &DisplayXRDisplay::get_perspective_factor);

	ADD_GROUP("Display Rig", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "virtual_display_height", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m"), "set_virtual_display_height", "get_virtual_display_height");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "perspective_factor", PROPERTY_HINT_RANGE, "0.1,10,0.01"), "set_perspective_factor", "get_perspective_factor");
}

void DisplayXRDisplay::fill_rig(dxr::RigParams &r_rig) const {
	r_rig.camera_centric = false;
	// The display rig's factors are relative, in [0, 1].
	r_rig.ipd_factor = r_rig.ipd_factor > 1.0f ? 1.0f : r_rig.ipd_factor;
	r_rig.parallax_factor = r_rig.parallax_factor > 1.0f ? 1.0f : r_rig.parallax_factor;
	r_rig.virtual_display_height = virtual_display_height;
	r_rig.perspective_factor = perspective_factor;
}

float DisplayXRDisplay::get_fallback_fov() const {
	// As seen from the nominal viewer: the display fills the view vertically.
	float height = dxr::DEFAULT_DISPLAY_HEIGHT_M;
	float distance = dxr::DEFAULT_VIEWER_DISTANCE_M;
	if (DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
		Dictionary info = xr->get_display_info();
		if ((bool)info.get("valid", false)) {
			Vector2 size = info["size_meters"];
			Vector3 viewer = info["nominal_viewer"];
			if (size.y > 0.0f && viewer.z > 0.0f) {
				height = size.y;
				distance = viewer.z;
			}
		}
	}
	return (float)(2.0 * std::atan(0.5 * height / distance) * 180.0 / Math::PI);
}
