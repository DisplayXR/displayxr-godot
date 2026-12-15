// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The rig's stereo picking: screen <-> world through the located views, and
// the stand-in for the viewport's physics object picking. The picking follows
// Viewport::_process_picking (3D part): events queued after unhandled input,
// processed in the physics frame, a passive hover each frame without mouse
// events, input_capture_on_drag, mouse_entered / mouse_exited.

#include "displayxr_rig.h"

#include "displayxr_interface.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/input_event_mouse.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/input_event_screen_drag.hpp>
#include <godot_cpp/classes/input_event_screen_touch.hpp>
#include <godot_cpp/classes/physics_direct_space_state3d.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/world3d.hpp>
#include <godot_cpp/core/object.hpp>

using namespace godot;

namespace {

// Marks a viewport whose physics object picking a rig took over (it was on).
const char *const PICKING_META = "_displayxr_object_picking";
// Godot's InputEvent::DEVICE_ID_INTERNAL (not exposed): the passive hover.
constexpr int DEVICE_ID_INTERNAL = -2;
// Bodies with input_ray_pickable off are skipped this many times per ray.
constexpr int MAX_UNPICKABLE_HITS = 8;
// Events queued between two physics frames, at most.
constexpr size_t MAX_PICK_EVENTS = 64;

// The project's physics/common/enable_object_picking, read once: Godot reads
// it at start-up too.
bool project_picks_objects() {
	static const bool picks = (bool)dxr::get_setting("physics/common/enable_object_picking", true);
	return picks;
}

bool is_pick_event(const Ref<InputEvent> &p_event) {
	return Object::cast_to<InputEventMouse>(p_event.ptr()) || Object::cast_to<InputEventScreenDrag>(p_event.ptr()) ||
			Object::cast_to<InputEventScreenTouch>(p_event.ptr());
}

bool get_event_position(const Ref<InputEvent> &p_event, Vector2 &r_position) {
	if (const InputEventMouse *mouse = Object::cast_to<InputEventMouse>(p_event.ptr())) {
		r_position = mouse->get_position();
	} else if (const InputEventScreenDrag *drag = Object::cast_to<InputEventScreenDrag>(p_event.ptr())) {
		r_position = drag->get_position();
	} else if (const InputEventScreenTouch *touch = Object::cast_to<InputEventScreenTouch>(p_event.ptr())) {
		r_position = touch->get_position();
	} else {
		return false;
	}
	return true;
}

bool is_left_button(const Ref<InputEvent> &p_event, bool p_pressed) {
	const InputEventMouseButton *button = Object::cast_to<InputEventMouseButton>(p_event.ptr());
	return button && button->get_button_index() == MOUSE_BUTTON_LEFT && button->is_pressed() == p_pressed;
}

template <typename T>
T *get_instance(ObjectID p_id) {
	return p_id.is_valid() ? Object::cast_to<T>(ObjectDB::get_instance((uint64_t)p_id)) : nullptr;
}

} // namespace

// ---------------------------------------------------------------------------
// Screen <-> world
// ---------------------------------------------------------------------------

Vector2 DisplayXRRig::get_screen_size() const {
	// The viewport's 2D units, which input events are in: while XR renders the
	// main window, DisplayXRInterface keeps its global canvas transform at
	// window / render target, so the mouse is in these units too.
	const Viewport *viewport = is_inside_tree() ? get_viewport() : nullptr;
	return viewport ? viewport->get_visible_rect().size : Vector2();
}

Rect2 DisplayXRRig::get_view_canvas() const {
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	Rect2 zone;
	if (xr_active && xr && is_current() && xr->get_view_canvas(zone)) {
		return zone;
	}
	return Rect2(Vector2(), get_screen_size());
}

bool DisplayXRRig::get_frustum(Eye p_eye, dxr::EyeFrustum &r_frustum) const {
	const Vector2 size = get_screen_size();
	if (size.x <= 0.0f || size.y <= 0.0f) {
		return false;
	}
	// The located views belong to the rig that renders them: the current one.
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (xr_active && xr && is_current() && xr->get_frame_views().is_valid()) {
		const dxr::FrameViews &views = xr->get_frame_views();
		switch (p_eye) {
			case EYE_LEFT:
				r_frustum = dxr::eye_frustum(views.view(0));
				break;
			case EYE_RIGHT:
				r_frustum = dxr::eye_frustum(views.view(1));
				break;
			default:
				r_frustum = dxr::cyclopean_frustum(views.view(0), views.view(1));
				break;
		}
		return true;
	}
	get_plain_frustum(size.x / size.y, r_frustum);
	return true;
}

Transform3D DisplayXRRig::get_eye_world_transform(const dxr::EyeFrustum &p_frustum) const {
	return get_camera_transform() * p_frustum.pose;
}

Transform3D DisplayXRRig::get_eye_transform(Eye p_eye) const {
	dxr::EyeFrustum frustum;
	ERR_FAIL_COND_V_MSG(!get_frustum(p_eye, frustum), Transform3D(), "The rig is not inside the scene tree.");
	return get_eye_world_transform(frustum);
}

Vector3 DisplayXRRig::project_stereo_ray_origin(const Vector2 &p_screen_point, Eye p_eye) const {
	return get_eye_transform(p_eye).origin;
}

Vector3 DisplayXRRig::project_stereo_ray_normal(const Vector2 &p_screen_point, Eye p_eye) const {
	dxr::EyeFrustum frustum;
	ERR_FAIL_COND_V_MSG(!get_frustum(p_eye, frustum), Vector3(0, 0, -1), "The rig is not inside the scene tree.");
	const Rect2 canvas = get_view_canvas();
	const Vector3 direction = dxr::frustum_direction(frustum, (p_screen_point - canvas.position) / canvas.size);
	return get_eye_world_transform(frustum).basis.xform(direction).normalized();
}

Vector3 DisplayXRRig::project_stereo_position(const Vector2 &p_screen_point, float p_z_depth, Eye p_eye) const {
	dxr::EyeFrustum frustum;
	ERR_FAIL_COND_V_MSG(!get_frustum(p_eye, frustum), Vector3(), "The rig is not inside the scene tree.");
	const Rect2 canvas = get_view_canvas();
	// The direction has z = -1: scaled by the depth, a point on the plane at
	// that distance in front of the eye.
	const Vector3 direction = dxr::frustum_direction(frustum, (p_screen_point - canvas.position) / canvas.size);
	return get_eye_world_transform(frustum).xform(direction * p_z_depth);
}

Vector2 DisplayXRRig::unproject_stereo_position(const Vector3 &p_world_point, Eye p_eye) const {
	dxr::EyeFrustum frustum;
	ERR_FAIL_COND_V_MSG(!get_frustum(p_eye, frustum), Vector2(), "The rig is not inside the scene tree.");
	const Vector3 eye_space = get_eye_world_transform(frustum).affine_inverse().xform(p_world_point);
	Vector2 uv;
	if (!dxr::frustum_project(frustum, eye_space, uv)) {
		return Vector2(); // at or behind the eye: see is_stereo_position_behind()
	}
	const Rect2 canvas = get_view_canvas();
	return canvas.position + uv * canvas.size;
}

bool DisplayXRRig::is_stereo_position_behind(const Vector3 &p_world_point, Eye p_eye) const {
	dxr::EyeFrustum frustum;
	ERR_FAIL_COND_V_MSG(!get_frustum(p_eye, frustum), false, "The rig is not inside the scene tree.");
	const Vector3 eye_space = get_eye_world_transform(frustum).affine_inverse().xform(p_world_point);
	return -eye_space.z < get_near();
}

// ---------------------------------------------------------------------------
// Object picking
// ---------------------------------------------------------------------------

bool DisplayXRRig::needs_stereo_picking() const {
	// The plain camera rig's view is Camera3D's: the viewport's own picking
	// is exact there (and covers 2D physics picking too).
	return stereo_object_picking && (xr_active || plain_eye != Transform3D());
}

void DisplayXRRig::update_picking_takeover() {
	const bool wanted = is_inside_tree() && is_current() && needs_stereo_picking();
	if (wanted == picking_taken) {
		return;
	}
	if (!wanted) {
		release_picking();
		return;
	}
	Viewport *viewport = get_viewport();
	// Godot turns the main viewport's picking off for good the first time it
	// picks in stereo, which can be before a rig takes over (a script that
	// starts DisplayXR itself): there the project setting says whether the
	// game picks. Other viewports have only their own flag.
	const bool root = viewport == get_tree()->get_root();
	const bool wanted_by_game = viewport->get_physics_object_picking() || viewport->has_meta(PICKING_META) ||
			(root && project_picks_objects());
	if (!wanted_by_game) {
		return; // the game keeps object picking off
	}
	viewport->set_physics_object_picking(false);
	viewport->set_meta(PICKING_META, true);
	picking_taken = true;
	if (ray_query.is_null()) {
		ray_query.instantiate();
		ray_query->set_collide_with_areas(true);
		ray_result.instantiate();
	}
	DisplayXRPickInput *input = memnew(DisplayXRPickInput);
	input->rig = ObjectID(get_instance_id());
	input->set_name("DisplayXRPickInput");
	// The viewport's own picking also runs while the game is paused.
	input->set_process_mode(PROCESS_MODE_ALWAYS);
	input->set_process_unhandled_input(true);
	input->set_physics_process(true);
	// Deferred: start() runs this while the scene is being added.
	viewport->call_deferred("add_child", input, false, INTERNAL_MODE_FRONT);
	pick_input = ObjectID(input->get_instance_id());
}

void DisplayXRRig::release_picking() {
	if (!picking_taken) {
		return;
	}
	picking_taken = false;
	set_hovered(nullptr);
	captured = ObjectID();
	last_event_object = ObjectID();
	pick_events.clear();
	if (DisplayXRPickInput *input = get_instance<DisplayXRPickInput>(pick_input)) {
		input->rig = ObjectID();
		input->queue_free();
	}
	pick_input = ObjectID();

	// Give the viewport its picking back, unless the camera that now renders
	// it is a rig that takes it over again (in either order of processing).
	Viewport *viewport = is_inside_tree() ? get_viewport() : nullptr;
	if (!viewport || !viewport->has_meta(PICKING_META)) {
		return;
	}
	const DisplayXRRig *next = Object::cast_to<DisplayXRRig>(viewport->get_camera_3d());
	if (next && next != this && next->needs_stereo_picking()) {
		return;
	}
	viewport->remove_meta(PICKING_META);
	viewport->set_physics_object_picking(true);
}

void DisplayXRRig::queue_pick_event(const Ref<InputEvent> &p_event) {
	if (pick_events.size() < MAX_PICK_EVENTS) {
		pick_events.push_back(p_event);
	}
}

void DisplayXRRig::process_picking() {
	if (!picking_taken || !is_inside_tree()) {
		pick_events.clear();
		return;
	}
	Viewport *viewport = get_viewport();
	if (Input::get_singleton()->get_mouse_mode() == Input::MOUSE_MODE_CAPTURED) {
		pick_events.clear();
		return;
	}

	// Without a mouse event this frame, a passive hover at the mouse: the
	// objects or the eyes may have moved. Not over a Control, like Godot's.
	bool has_mouse_event = false;
	for (const Ref<InputEvent> &event : pick_events) {
		if (Object::cast_to<InputEventMouse>(event.ptr())) {
			has_mouse_event = true;
			break;
		}
	}
	if (!has_mouse_event && !viewport->gui_get_hovered_control()) {
		const Vector2 mouse = viewport->get_mouse_position();
		if (Rect2(Vector2(), get_screen_size()).has_point(mouse)) {
			PickHit hit;
			CollisionObject3D *object = pick(mouse, hit) ? get_instance<CollisionObject3D>(hit.object) : nullptr;
			if (object && !object->can_process()) {
				object = nullptr;
			}
			set_hovered(object);
			CollisionObject3D *target = get_instance<CollisionObject3D>(captured);
			if (!target) {
				target = object;
			}
			if (target) {
				send_input_event(target, Ref<InputEvent>(), hit, mouse);
			}
		}
	}

	Vector2 last_position(1e20f, 1e20f);
	PickHit hit;
	bool hit_valid = false;
	for (const Ref<InputEvent> &event : pick_events) {
		Vector2 position;
		if (!get_event_position(event, position)) {
			continue;
		}
		const bool is_mouse = Object::cast_to<InputEventMouse>(event.ptr()) != nullptr;

		// A captured object gets this event; a left-button release (or the
		// object leaving the tree) ends the capture.
		CollisionObject3D *capture = get_instance<CollisionObject3D>(captured);
		if (capture && !capture->is_inside_tree()) {
			capture = nullptr;
		}
		if (!capture || is_left_button(event, false)) {
			captured = ObjectID();
		}

		if (position != last_position) {
			hit_valid = pick(position, hit);
			last_position = position;
		}
		CollisionObject3D *object = hit_valid ? get_instance<CollisionObject3D>(hit.object) : nullptr;
		if (object && !object->can_process()) {
			object = nullptr;
		}
		if (!capture && object && object->get_capture_input_on_drag() && is_left_button(event, true)) {
			captured = ObjectID(object->get_instance_id());
		}
		if (is_mouse) {
			set_hovered(object);
		}
		if (CollisionObject3D *target = capture ? capture : object) {
			send_input_event(target, event, hit, position);
		}
	}
	pick_events.clear();
}

bool DisplayXRRig::pick(const Vector2 &p_screen_point, PickHit &r_hit) {
	dxr::EyeFrustum frustum;
	if (!get_frustum(EYE_CENTER, frustum)) {
		return false;
	}
	Ref<World3D> world = get_world_3d();
	PhysicsDirectSpaceState3D *space = world.is_valid() ? world->get_direct_space_state() : nullptr;
	if (!space) {
		return false;
	}
	const Rect2 canvas = get_view_canvas();
	const Transform3D eye = get_eye_world_transform(frustum);
	const Vector3 direction = eye.basis.xform(dxr::frustum_direction(frustum, (p_screen_point - canvas.position) / canvas.size)).normalized();
	ray_query->set_from(eye.origin);
	ray_query->set_to(eye.origin + direction * get_far());
	if (!ray_excluded.is_empty()) {
		ray_excluded.clear();
		ray_query->set_exclude(ray_excluded);
	}

	// The viewport's picking skips bodies with input_ray_pickable off inside
	// the physics query; from an extension, they are excluded and the ray cast
	// again.
	for (int i = 0; i <= MAX_UNPICKABLE_HITS; i++) {
		if (!space->intersect_ray_into(ray_query, ray_result)) {
			return false;
		}
		const CollisionObject3D *object = Object::cast_to<CollisionObject3D>(ray_result->get_collider());
		if (object && object->is_ray_pickable()) {
			r_hit.object = ObjectID(object->get_instance_id());
			r_hit.position = ray_result->get_position();
			r_hit.normal = ray_result->get_normal();
			r_hit.shape = ray_result->get_collider_shape();
			return true;
		}
		ray_excluded.push_back(ray_result->get_collider_rid());
		ray_query->set_exclude(ray_excluded);
	}
	return false;
}

void DisplayXRRig::set_hovered(CollisionObject3D *p_object) {
	const ObjectID id = p_object ? ObjectID(p_object->get_instance_id()) : ObjectID();
	if (id == hovered) {
		return;
	}
	if (CollisionObject3D *previous = get_instance<CollisionObject3D>(hovered)) {
		if (previous->is_inside_tree()) {
			if (previous->has_method("_mouse_exit")) {
				previous->call("_mouse_exit");
			}
			previous->emit_signal("mouse_exited");
		}
	}
	hovered = id;
	if (p_object) {
		if (p_object->has_method("_mouse_enter")) {
			p_object->call("_mouse_enter");
		}
		p_object->emit_signal("mouse_entered");
	}
}

void DisplayXRRig::send_input_event(CollisionObject3D *p_object, const Ref<InputEvent> &p_event, const PickHit &p_hit, const Vector2 &p_position) {
	if (!p_object->is_inside_tree()) {
		last_event_object = ObjectID();
		return;
	}
	const Transform3D object_transform = p_object->get_global_transform();
	const Transform3D camera_transform = get_global_transform();
	const ObjectID id(p_object->get_instance_id());
	Ref<InputEvent> event = p_event;
	if (event.is_null()) {
		// The passive hover: only when something moved.
		if (id == last_event_object && object_transform == last_event_object_transform && camera_transform == last_event_camera_transform) {
			return;
		}
		Input *input = Input::get_singleton();
		Ref<InputEventMouseMotion> motion;
		motion.instantiate();
		motion->set_device(DEVICE_ID_INTERNAL);
		motion->set_position(p_position);
		motion->set_global_position(p_position);
		motion->set_alt_pressed(input->is_key_pressed(KEY_ALT));
		motion->set_shift_pressed(input->is_key_pressed(KEY_SHIFT));
		motion->set_ctrl_pressed(input->is_key_pressed(KEY_CTRL));
		motion->set_meta_pressed(input->is_key_pressed(KEY_META));
		motion->set_button_mask(input->get_mouse_button_mask());
		event = motion;
	}
	// The object's _input_event (a script's) and its input_event signal, as
	// CollisionObject3D does it.
	if (p_object->has_method("_input_event")) {
		p_object->call("_input_event", this, event, p_hit.position, p_hit.normal, p_hit.shape);
	}
	p_object->emit_signal("input_event", this, event, p_hit.position, p_hit.normal, p_hit.shape);
	last_event_object = id;
	last_event_object_transform = object_transform;
	last_event_camera_transform = camera_transform;
}

// ---------------------------------------------------------------------------
// DisplayXRPickInput
// ---------------------------------------------------------------------------

void DisplayXRPickInput::_unhandled_input(const Ref<InputEvent> &p_event) {
	DisplayXRRig *target = get_instance<DisplayXRRig>(rig);
	if (!target || !is_pick_event(p_event) || Input::get_singleton()->get_mouse_mode() == Input::MOUSE_MODE_CAPTURED) {
		return;
	}
	target->queue_pick_event(p_event);
	get_viewport()->set_input_as_handled();
}

void DisplayXRPickInput::_physics_process(double p_delta) {
	if (DisplayXRRig *target = get_instance<DisplayXRRig>(rig)) {
		target->process_picking();
	}
}
