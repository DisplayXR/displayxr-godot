// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The rig nodes: session following, the plain camera and the rig values.
// Picking is in displayxr_rig_picking.cpp.

#include "displayxr_rig.h"

#include "displayxr_input.h"
#include "displayxr_interface.h"
#include "displayxr_openxr.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/sub_viewport.hpp>
#include <godot_cpp/classes/sub_viewport_container.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/xr_origin3d.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <cmath>

using namespace godot;

namespace {

constexpr float MIN_VIEWER_DISTANCE = 1.0e-3f;

// Camera3D's notifications (not exposed to extensions).
constexpr int NOTIFICATION_CAMERA_BECAME_CURRENT = 50;
constexpr int NOTIFICATION_CAMERA_LOST_CURRENT = 51;

bool is_editor() {
	return Engine::get_singleton()->is_editor_hint();
}

float clamp_factor(float p_value) {
	return p_value < 0.0f ? 0.0f : p_value;
}

// The rig node (as rendered) relative to its XROrigin3D: where the rig frame
// sits for XR nodes under that origin. Its global transform without one.
Transform3D rig_in_origin(const Camera3D *p_rig) {
	const Transform3D camera = p_rig->get_camera_transform();
	for (Node *node = p_rig->get_parent(); node; node = node->get_parent()) {
		if (XROrigin3D *origin = Object::cast_to<XROrigin3D>(node)) {
			return origin->get_global_transform().affine_inverse() * camera;
		}
	}
	return camera;
}

} // namespace

// ---------------------------------------------------------------------------
// DisplayXRRig
// ---------------------------------------------------------------------------

void DisplayXRRig::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_auto_start", "enabled"), &DisplayXRRig::set_auto_start);
	ClassDB::bind_method(D_METHOD("get_auto_start"), &DisplayXRRig::get_auto_start);
	ClassDB::bind_method(D_METHOD("set_restart_on_focus", "enabled"), &DisplayXRRig::set_restart_on_focus);
	ClassDB::bind_method(D_METHOD("get_restart_on_focus"), &DisplayXRRig::get_restart_on_focus);
	ClassDB::bind_method(D_METHOD("set_ipd_factor", "value"), &DisplayXRRig::set_ipd_factor);
	ClassDB::bind_method(D_METHOD("get_ipd_factor"), &DisplayXRRig::get_ipd_factor);
	ClassDB::bind_method(D_METHOD("set_parallax_factor", "value"), &DisplayXRRig::set_parallax_factor);
	ClassDB::bind_method(D_METHOD("get_parallax_factor"), &DisplayXRRig::get_parallax_factor);
	ClassDB::bind_method(D_METHOD("set_stereo_object_picking", "enabled"), &DisplayXRRig::set_stereo_object_picking);
	ClassDB::bind_method(D_METHOD("get_stereo_object_picking"), &DisplayXRRig::get_stereo_object_picking);
	ClassDB::bind_method(D_METHOD("start"), &DisplayXRRig::start);
	ClassDB::bind_method(D_METHOD("is_xr_active"), &DisplayXRRig::is_xr_active);

	ClassDB::bind_method(D_METHOD("project_stereo_ray_origin", "screen_point", "eye"), &DisplayXRRig::project_stereo_ray_origin, DEFVAL(EYE_CENTER));
	ClassDB::bind_method(D_METHOD("project_stereo_ray_normal", "screen_point", "eye"), &DisplayXRRig::project_stereo_ray_normal, DEFVAL(EYE_CENTER));
	ClassDB::bind_method(D_METHOD("project_stereo_position", "screen_point", "z_depth", "eye"), &DisplayXRRig::project_stereo_position, DEFVAL(EYE_CENTER));
	ClassDB::bind_method(D_METHOD("unproject_stereo_position", "world_point", "eye"), &DisplayXRRig::unproject_stereo_position, DEFVAL(EYE_CENTER));
	ClassDB::bind_method(D_METHOD("is_stereo_position_behind", "world_point", "eye"), &DisplayXRRig::is_stereo_position_behind, DEFVAL(EYE_CENTER));
	ClassDB::bind_method(D_METHOD("get_eye_transform", "eye"), &DisplayXRRig::get_eye_transform, DEFVAL(EYE_CENTER));

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_start"), "set_auto_start", "get_auto_start");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "restart_on_focus"), "set_restart_on_focus", "get_restart_on_focus");
	ADD_GROUP("Stereo", "");
	// Hints for the camera rig; the display rig narrows them to [0, 1].
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ipd_factor", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater"), "set_ipd_factor", "get_ipd_factor");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "parallax_factor", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater"), "set_parallax_factor", "get_parallax_factor");
	ADD_GROUP("Picking", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "stereo_object_picking"), "set_stereo_object_picking", "get_stereo_object_picking");

	BIND_ENUM_CONSTANT(EYE_CENTER);
	BIND_ENUM_CONSTANT(EYE_LEFT);
	BIND_ENUM_CONSTANT(EYE_RIGHT);
}

DisplayXRRig::DisplayXRRig() {
	// Until DisplayXR starts, a tracker nothing provides yet. Godot's OpenXR
	// module runs its "head" tracker from launch: following it, this camera
	// would take two views in a plain viewport and move to the head pose.
	set_tracker(StringName(DisplayXROpenXRExtension::RIG_TRACKER));
}

void DisplayXRRig::_validate_property(PropertyInfo &p_property) const {
	// The rig owns the projection: its own fov / display values set it, and
	// the views come from the runtime. It frames by height. It picks its
	// tracker too (attach()).
	if (p_property.name == StringName("fov") || p_property.name == StringName("projection") ||
			p_property.name == StringName("size") || p_property.name == StringName("frustum_offset") ||
			p_property.name == StringName("tracker")) {
		p_property.usage = PROPERTY_USAGE_NONE;
	} else if (p_property.name == StringName("keep_aspect")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

void DisplayXRRig::_notification(int p_what) {
	// Native notifications (Camera3D's, XRCamera3D's) run before these.
	switch (p_what) {
		case NOTIFICATION_READY: {
			set_notify_transform(true);
			// The game has it on already (XRCamera3D); the editor preview
			// follows near / far changes through it.
			set_process_internal(true);
			rig_changed();
			if (auto_start && !is_editor()) {
				start();
			}
		} break;
		case NOTIFICATION_CAMERA_BECAME_CURRENT:
		case NOTIFICATION_CAMERA_LOST_CURRENT: {
			// Camera3D resets internal processing here (off in the editor).
			set_process_internal(true);
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			if (is_editor()) {
				update_plain_camera();
			} else {
				process_rig();
				update_picking_takeover();
			}
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			// Camera3D has just set the rendering server's transform to the node.
			plain_eye_applied = false;
			view_origin_applied = false;
			apply_plain_eye();
			apply_view_origin();
		} break;
		case NOTIFICATION_APPLICATION_FOCUS_IN: {
			restart_after_fall_back();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			restart_pending = false;
			release_picking();
			show_container_drawing();
			plain_eye_applied = false;
			view_origin_applied = false;
		} break;
	}
}

PackedStringArray DisplayXRRig::_get_configuration_warnings() const {
	// The project settings DisplayXR needs (Godot itself warns when the node
	// is not under an XROrigin3D).
	PackedStringArray warnings;
	if (!(bool)dxr::get_setting("xr/shaders/enabled", false)) {
		warnings.push_back("Turn on Project Settings > XR > Shaders > Enabled: Godot compiles the shaders that render both views only with it on.");
	}
	if ((bool)dxr::get_setting_with_override("xr/openxr/enabled", false)) {
		return warnings; // Godot's OpenXR module: any renderer and driver.
	}
	// The plugin's own session (Windows): Direct3D 12, Forward+ or Mobile.
	if (String(dxr::get_setting("rendering/renderer/rendering_method", "forward_plus")) == "gl_compatibility") {
		warnings.push_back("DisplayXR's own session needs the Forward+ or Mobile renderer. For the Compatibility renderer, turn on XR > OpenXR > Enabled.");
	}
	if (String(dxr::get_setting("rendering/rendering_device/driver.windows", "d3d12")) != "d3d12") {
		warnings.push_back("DisplayXR's own session runs on Direct3D 12: set Rendering > Rendering Device > Driver (Windows) to d3d12, or turn on XR > OpenXR > Enabled for any driver.");
	}
	return warnings;
}

void DisplayXRRig::set_ipd_factor(float p_value) {
	ipd_factor = clamp_factor(p_value);
}

void DisplayXRRig::set_parallax_factor(float p_value) {
	parallax_factor = clamp_factor(p_value);
}

void DisplayXRRig::set_stereo_object_picking(bool p_enabled) {
	stereo_object_picking = p_enabled;
	if (!p_enabled) {
		release_picking();
	}
}

void DisplayXRRig::rig_changed() {
	update_gizmos();
	update_plain_camera();
}

void DisplayXRRig::set_restart_on_focus(bool p_enabled) {
	restart_on_focus = p_enabled;
	if (!p_enabled) {
		restart_pending = false;
	}
}

void DisplayXRRig::restart_after_fall_back() {
	if (!restart_pending || is_editor()) {
		return;
	}
	restart_pending = false;
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr || xr->is_initialized()) {
		return; // started again meanwhile
	}
	dxr::log_info("the window has the focus again: starting DisplayXR again.");
	if (!start()) {
		// Still 2D (the runtime is not back yet): try again at the next focus.
		restart_pending = true;
	}
}

bool DisplayXRRig::start() {
	if (is_editor() || !is_inside_tree()) {
		return false;
	}
	DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr) {
		return false;
	}
	// Before the interface starts, so the first render target fits the
	// viewport (keep_2d_size applies to the root viewport only). XR goes on
	// only once the interface runs: Godot sizes an XR viewport to the running
	// interface's target, and to nothing while none runs.
	Viewport *viewport = get_viewport();
	xr->set_rig_viewport(viewport, viewport == get_tree()->get_root());
	if (!xr->is_initialized() && !xr->initialize()) {
		return false; // stays a plain camera
	}
	attach(xr);
	make_current();
	if (!viewport->is_using_xr()) {
		const SubViewport *sub = Object::cast_to<SubViewport>(viewport);
		viewport_view_count = sub ? sub->get_view_count() : 1;
		viewport->set_use_xr(true);
		enabled_viewport_xr = true;
	}
	update_container_drawing();
	// For the next frame's views: the scene processes after the XR server.
	push_rig(xr);
	// Before the next physics frame: Godot turns its own object picking off
	// for good the first time it picks in stereo.
	update_picking_takeover();
	return true;
}

void DisplayXRRig::attach(const DisplayXRInterface *p_xr) {
	// On Godot's OpenXR module the "head" tracker follows the runtime's head
	// pose and would move the node; the rig tracker never gets a pose.
	set_tracker(p_xr->is_openxr_module() ? StringName(DisplayXROpenXRExtension::RIG_TRACKER) : StringName("head"));
	xr_active = true;
	restart_pending = false;
	// The views are relative to the node: the rendering server's camera goes
	// back to it.
	if (plain_eye_applied && is_inside_tree()) {
		RenderingServer::get_singleton()->camera_set_transform(get_camera_rid(), get_camera_transform());
	}
	plain_eye_applied = false;
}

void DisplayXRRig::detach() {
	xr_active = false;
	if (view_origin_applied && is_inside_tree()) {
		RenderingServer::get_singleton()->camera_set_transform(get_camera_rid(), get_camera_transform());
	}
	view_origin_applied = false;
	// A rig in a SubViewport: the interface only resets the main viewport.
	if (enabled_viewport_xr) {
		enabled_viewport_xr = false;
		if (Viewport *viewport = get_viewport()) {
			viewport->set_use_xr(false);
			restore_view_count(viewport);
		}
	}
	show_container_drawing();
	update_plain_camera();
	set_server_projection();
	apply_plain_eye();
}

void DisplayXRRig::restore_view_count(Viewport *p_viewport) const {
	// XR gave the SubViewport the views' count, and turning XR off leaves
	// it: two views over one camera view render nothing. A stretching
	// container refuses a size change from here, so stretch is off for the
	// moment (turning it back on sizes the viewport as before). Then the
	// render target, which may keep its layers at an unchanged size.
	SubViewport *sub = Object::cast_to<SubViewport>(p_viewport);
	if (!sub || sub->get_view_count() == viewport_view_count) {
		return;
	}
	SubViewportContainer *container = Object::cast_to<SubViewportContainer>(sub->get_parent());
	const bool stretch = container && container->is_stretch_enabled();
	if (stretch) {
		container->set_stretch(false);
	}
	sub->set_view_count(viewport_view_count);
	if (stretch) {
		container->set_stretch(true);
	}
	DisplayXRInterface::rebuild_render_target(sub);
}

void DisplayXRRig::update_container_drawing() {
	// A SubViewportContainer draws its SubViewport's texture as one 2D image.
	// In XR that texture can have a layer per view, which Godot cannot draw:
	// it logs an error every frame. The runtime covers the window while
	// DisplayXR runs, so the rig hides the container's drawing in the
	// rendering server only. The node stays visible, so the SubViewport
	// keeps rendering.
	SubViewportContainer *container = nullptr;
	if (xr_active && is_inside_tree()) {
		const SubViewport *sub = Object::cast_to<SubViewport>(get_viewport());
		if (sub && sub->is_using_xr()) {
			container = Object::cast_to<SubViewportContainer>(sub->get_parent());
		}
	}
	if (container && ObjectID(container->get_instance_id()) == hidden_container) {
		return;
	}
	show_container_drawing();
	if (!container) {
		return;
	}
	hidden_container = ObjectID(container->get_instance_id());
	RenderingServer::get_singleton()->canvas_item_set_visible(container->get_canvas_item(), false);
	// Showing the node again sets the server's visibility again.
	container->connect("visibility_changed", callable_mp(this, &DisplayXRRig::on_container_visibility_changed));
}

void DisplayXRRig::show_container_drawing() {
	if (!hidden_container.is_valid()) {
		return;
	}
	SubViewportContainer *container = Object::cast_to<SubViewportContainer>(ObjectDB::get_instance((uint64_t)hidden_container));
	hidden_container = ObjectID();
	if (!container) {
		return; // freed: nothing to restore
	}
	container->disconnect("visibility_changed", callable_mp(this, &DisplayXRRig::on_container_visibility_changed));
	RenderingServer::get_singleton()->canvas_item_set_visible(container->get_canvas_item(), container->is_visible());
}

void DisplayXRRig::on_container_visibility_changed() {
	const SubViewportContainer *container = hidden_container.is_valid() ? Object::cast_to<SubViewportContainer>(ObjectDB::get_instance((uint64_t)hidden_container)) : nullptr;
	if (container && container->is_visible()) {
		RenderingServer::get_singleton()->canvas_item_set_visible(container->get_canvas_item(), false);
	}
}

void DisplayXRRig::set_server_projection() {
	// XRCamera3D gave the rendering server's camera the views' projections,
	// two in stereo, and Camera3D sets its own again only when a value
	// changes. A rig that stopped in 3D would keep two views over a viewport
	// that has one again, and Godot would render nothing.
	RenderingServer *rs = RenderingServer::get_singleton();
	const RID camera = get_camera_rid();
	switch (get_projection()) {
		case PROJECTION_PERSPECTIVE:
			rs->camera_set_perspective(camera, get_fov(), get_near(), get_far());
			break;
		case PROJECTION_ORTHOGONAL:
			rs->camera_set_orthogonal(camera, get_size(), get_near(), get_far());
			break;
		case PROJECTION_FRUSTUM:
			rs->camera_set_frustum(camera, get_size(), get_frustum_offset(), get_near(), get_far());
			break;
	}
}

void DisplayXRRig::push_rig(DisplayXRInterface *p_xr) const {
	dxr::RigParams params;
	params.ipd_factor = ipd_factor;
	params.parallax_factor = parallax_factor;
	fill_rig(params);
	p_xr->set_rig(params);
	// Hands and controllers come back in the rig frame (DisplayXRInput).
	if (DisplayXRInput *input = DisplayXRInput::get_singleton()) {
		input->set_rig_transform(rig_in_origin(this));
	}
}

void DisplayXRRig::process_rig() {
	DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	const bool running = xr && xr->is_initialized();
	if (running != xr_active) {
		if (running) {
			// Started by another rig or a script: ready to take over when
			// made current.
			attach(xr);
			update_picking_takeover();
		} else {
			// DisplayXR stopped (a fallback to 2D): a plain camera again.
			// The current rig starts it again at the next focus if the
			// runtime stopped or lost the plugin's own session.
			restart_pending = restart_on_focus && is_current() && xr && xr->did_session_fall_back();
			detach();
		}
	}
	// A script may turn the SubViewport's XR on after the rig attached.
	update_container_drawing();
	if (!xr_active) {
		update_plain_camera();
		return;
	}
	// The current camera's rig drives the views: make_current() on another
	// rig switches to it.
	if (is_current()) {
		push_rig(xr);
		// XRCamera3D has just handed Godot this frame's offsets (its internal
		// process runs before this one).
		apply_view_origin();
	}
}

void DisplayXRRig::update_plain_camera() {
	if (xr_active) {
		return;
	}
	dxr::EyeFrustum frustum;
	get_plain_frustum(1.0f, frustum);
	const real_t z_near = get_near();
	const real_t z_far = get_far();
	const bool centred = std::abs(frustum.tan_up + frustum.tan_down) < 1.0e-6f &&
			std::abs(frustum.tan_left + frustum.tan_right) < 1.0e-6f;
	// Camera3D skips both when nothing changed.
	if (centred) {
		set_perspective((real_t)Math::rad_to_deg(2.0 * std::atan((double)frustum.tan_up)), z_near, z_far);
	} else {
		const Vector2 offset(0.5f * (frustum.tan_left + frustum.tan_right) * z_near, 0.5f * (frustum.tan_up + frustum.tan_down) * z_near);
		set_frustum((frustum.tan_up - frustum.tan_down) * z_near, offset, z_near, z_far);
	}
	if (frustum.pose != plain_eye) {
		plain_eye = frustum.pose;
		plain_eye_applied = false;
		apply_plain_eye();
	}
}

void DisplayXRRig::apply_plain_eye() {
	// Camera3D sets the rendering server's camera to the node on every
	// transform change; an eye off the node is set again after it.
	if (xr_active || plain_eye_applied || !is_inside_tree()) {
		return;
	}
	const bool at_node = plain_eye == Transform3D();
	if (!at_node) {
		RenderingServer::get_singleton()->camera_set_transform(get_camera_rid(), get_camera_transform() * plain_eye);
	}
	plain_eye_applied = !at_node;
}

void DisplayXRRig::apply_view_origin() {
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr_active || !xr || !is_inside_tree() || !is_current()) {
		return;
	}
	const Transform3D &origin = xr->get_frame_views().render_origin();
	if (origin == Transform3D() && !view_origin_applied) {
		return; // the rendering server's camera is already at the node
	}
	RenderingServer::get_singleton()->camera_set_transform(get_camera_rid(), get_camera_transform() * origin);
	view_origin_applied = origin != Transform3D();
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
	update_gizmos();
}

void DisplayXRCamera::set_vertical_fov(float p_degrees) {
	vertical_fov = p_degrees < 1.0f ? 1.0f : (p_degrees > 179.0f ? 179.0f : p_degrees);
	rig_changed();
}

void DisplayXRCamera::set_scale_depth_with_convergence(bool p_enabled) {
	scale_depth_with_convergence = p_enabled;
}

void DisplayXRCamera::fill_rig(dxr::RigParams &r_rig) const {
	r_rig.camera_centric = true;
	r_rig.convergence_diopters = convergence_distance > 0.0f ? 1.0f / convergence_distance : 0.0f;
	r_rig.vertical_fov = vertical_fov * (float)(Math::PI / 180.0);
	r_rig.scale_depth_with_convergence = scale_depth_with_convergence;
}

void DisplayXRCamera::get_plain_frustum(float p_aspect, dxr::EyeFrustum &r_frustum) const {
	const float half = std::tan(0.5f * vertical_fov * (float)(Math::PI / 180.0));
	r_frustum.pose = Transform3D();
	r_frustum.tan_up = half;
	r_frustum.tan_down = -half;
	r_frustum.tan_right = half * p_aspect;
	r_frustum.tan_left = -half * p_aspect;
}

// ---------------------------------------------------------------------------
// DisplayXRDisplay
// ---------------------------------------------------------------------------

void DisplayXRDisplay::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_virtual_display_height", "height"), &DisplayXRDisplay::set_virtual_display_height);
	ClassDB::bind_method(D_METHOD("get_virtual_display_height"), &DisplayXRDisplay::get_virtual_display_height);
	ClassDB::bind_method(D_METHOD("set_perspective_factor", "value"), &DisplayXRDisplay::set_perspective_factor);
	ClassDB::bind_method(D_METHOD("get_perspective_factor"), &DisplayXRDisplay::get_perspective_factor);
	ClassDB::bind_method(D_METHOD("get_effective_display_height"), &DisplayXRDisplay::get_effective_display_height);
	ClassDB::bind_method(D_METHOD("get_nominal_viewer"), &DisplayXRDisplay::get_nominal_viewer);

	ADD_GROUP("Display Rig", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "virtual_display_height", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m"), "set_virtual_display_height", "get_virtual_display_height");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "perspective_factor", PROPERTY_HINT_RANGE, "0.1,10,0.01"), "set_perspective_factor", "get_perspective_factor");
}

void DisplayXRDisplay::_validate_property(PropertyInfo &p_property) const {
	// The display rig's stereo factors are fractions of the real ones.
	if (p_property.name == StringName("ipd_factor") || p_property.name == StringName("parallax_factor")) {
		p_property.hint_string = "0,1,0.01";
	}
}

void DisplayXRDisplay::set_virtual_display_height(float p_value) {
	virtual_display_height = p_value < 0.0f ? 0.0f : p_value;
	rig_changed();
}

void DisplayXRDisplay::set_perspective_factor(float p_value) {
	perspective_factor = p_value < 0.1f ? 0.1f : (p_value > 10.0f ? 10.0f : p_value);
	rig_changed();
}

float DisplayXRDisplay::get_effective_display_height() const {
	if (virtual_display_height > 0.0f) {
		return virtual_display_height;
	}
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (xr && xr->get_native_display_info().valid && xr->get_native_display_info().height_m > 0.0f) {
		return xr->get_native_display_info().height_m;
	}
	return dxr::DEFAULT_DISPLAY_HEIGHT_M;
}

Vector3 DisplayXRDisplay::get_nominal_viewer() const {
	float physical_height = dxr::DEFAULT_DISPLAY_HEIGHT_M;
	XrVector3f viewer = { 0.0f, 0.0f, dxr::DEFAULT_VIEWER_DISTANCE_M };
	if (const DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
		const dxr::DisplayInfo &info = xr->get_native_display_info();
		if (info.valid && info.height_m > 0.0f) {
			physical_height = info.height_m;
			viewer = info.nominal_viewer;
		}
	}
	// Metres to world units, then the perspective factor (it scales the eye).
	const float scale = (virtual_display_height > 0.0f ? virtual_display_height / physical_height : 1.0f) * perspective_factor;
	return Vector3(viewer.x, viewer.y, viewer.z) * scale;
}

void DisplayXRDisplay::fill_rig(dxr::RigParams &r_rig) const {
	r_rig.camera_centric = false;
	// The display rig's factors are relative, in [0, 1].
	r_rig.ipd_factor = r_rig.ipd_factor > 1.0f ? 1.0f : r_rig.ipd_factor;
	r_rig.parallax_factor = r_rig.parallax_factor > 1.0f ? 1.0f : r_rig.parallax_factor;
	r_rig.virtual_display_height = virtual_display_height;
	r_rig.perspective_factor = perspective_factor;
}

void DisplayXRDisplay::get_plain_frustum(float p_aspect, dxr::EyeFrustum &r_frustum) const {
	// The eye at the nominal viewer, the window the virtual display: rows
	// framed exactly, columns from the viewport's aspect.
	const float height = get_effective_display_height();
	const Vector3 viewer = get_nominal_viewer();
	const float distance = viewer.z > MIN_VIEWER_DISTANCE ? viewer.z : MIN_VIEWER_DISTANCE;
	r_frustum.pose = Transform3D(Basis(), viewer);
	r_frustum.tan_up = (0.5f * height - viewer.y) / distance;
	r_frustum.tan_down = (-0.5f * height - viewer.y) / distance;
	const float half_width = 0.5f * (r_frustum.tan_up - r_frustum.tan_down) * p_aspect;
	const float centre_x = -viewer.x / distance;
	r_frustum.tan_left = centre_x - half_width;
	r_frustum.tan_right = centre_x + half_width;
}
