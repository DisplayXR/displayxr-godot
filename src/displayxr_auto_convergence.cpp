// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRAutoConvergence: sampling (physics frame), following and writing
// the rig's values (process frame). Follows the Unity plugin's component
// step by step; the math is in dxr_auto_convergence_math.cpp.

#include "displayxr_auto_convergence.h"

#include "displayxr_interface.h"
#include "displayxr_rig.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/geometry_instance3d.hpp>
#include <godot_cpp/classes/node3d.hpp>
#include <godot_cpp/classes/physics_direct_space_state3d.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/world3d.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/object.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace godot;
namespace ac = dxr::auto_convergence;

namespace {

// The rig's convergence range (as Unity's inverse-distance slider: 0..10 1/m).
constexpr float MAX_INVERSE_DISTANCE = 10.0f;
constexpr int MAX_RAY_GRID = 24;

float inverse_of(float p_distance) {
	return p_distance > 0.0f ? 1.0f / p_distance : 0.0f; // 0 = infinity
}

float distance_of(float p_inverse) {
	return p_inverse > 1e-6f ? 1.0f / p_inverse : 0.0f; // 0 = infinity
}

} // namespace

DisplayXRAutoConvergence::DisplayXRAutoConvergence() :
		workspace(MAX_SAMPLES) {
	sample_q.resize(MAX_SAMPLES);
	sample_u.resize(MAX_SAMPLES);
	sample_v.resize(MAX_SAMPLES);
}

void DisplayXRAutoConvergence::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_mode", "mode"), &DisplayXRAutoConvergence::set_mode);
	ClassDB::bind_method(D_METHOD("get_mode"), &DisplayXRAutoConvergence::get_mode);
	ClassDB::bind_method(D_METHOD("set_target", "target"), &DisplayXRAutoConvergence::set_target);
	ClassDB::bind_method(D_METHOD("get_target"), &DisplayXRAutoConvergence::get_target);
	ClassDB::bind_method(D_METHOD("set_drive_stereo_strength", "enabled"), &DisplayXRAutoConvergence::set_drive_stereo_strength);
	ClassDB::bind_method(D_METHOD("get_drive_stereo_strength"), &DisplayXRAutoConvergence::get_drive_stereo_strength);
	ClassDB::bind_method(D_METHOD("set_min_convergence_distance", "distance"), &DisplayXRAutoConvergence::set_min_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_min_convergence_distance"), &DisplayXRAutoConvergence::get_min_convergence_distance);
	ClassDB::bind_method(D_METHOD("set_max_convergence_distance", "distance"), &DisplayXRAutoConvergence::set_max_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_max_convergence_distance"), &DisplayXRAutoConvergence::get_max_convergence_distance);
	ClassDB::bind_method(D_METHOD("set_time_constant", "seconds"), &DisplayXRAutoConvergence::set_time_constant);
	ClassDB::bind_method(D_METHOD("get_time_constant"), &DisplayXRAutoConvergence::get_time_constant);
	ClassDB::bind_method(D_METHOD("set_depth_scale", "value"), &DisplayXRAutoConvergence::set_depth_scale);
	ClassDB::bind_method(D_METHOD("get_depth_scale"), &DisplayXRAutoConvergence::get_depth_scale);
	ClassDB::bind_method(D_METHOD("set_front_cap_degrees", "degrees"), &DisplayXRAutoConvergence::set_front_cap_degrees);
	ClassDB::bind_method(D_METHOD("get_front_cap_degrees"), &DisplayXRAutoConvergence::get_front_cap_degrees);
	ClassDB::bind_method(D_METHOD("set_behind_cap_degrees", "degrees"), &DisplayXRAutoConvergence::set_behind_cap_degrees);
	ClassDB::bind_method(D_METHOD("get_behind_cap_degrees"), &DisplayXRAutoConvergence::get_behind_cap_degrees);
	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &DisplayXRAutoConvergence::set_collision_mask);
	ClassDB::bind_method(D_METHOD("get_collision_mask"), &DisplayXRAutoConvergence::get_collision_mask);
	ClassDB::bind_method(D_METHOD("set_ignore_nearer_than", "distance"), &DisplayXRAutoConvergence::set_ignore_nearer_than);
	ClassDB::bind_method(D_METHOD("get_ignore_nearer_than"), &DisplayXRAutoConvergence::get_ignore_nearer_than);
	ClassDB::bind_method(D_METHOD("set_raycast_max_distance", "distance"), &DisplayXRAutoConvergence::set_raycast_max_distance);
	ClassDB::bind_method(D_METHOD("get_raycast_max_distance"), &DisplayXRAutoConvergence::get_raycast_max_distance);
	ClassDB::bind_method(D_METHOD("set_ray_columns", "columns"), &DisplayXRAutoConvergence::set_ray_columns);
	ClassDB::bind_method(D_METHOD("get_ray_columns"), &DisplayXRAutoConvergence::get_ray_columns);
	ClassDB::bind_method(D_METHOD("set_ray_rows", "rows"), &DisplayXRAutoConvergence::set_ray_rows);
	ClassDB::bind_method(D_METHOD("get_ray_rows"), &DisplayXRAutoConvergence::get_ray_rows);
	ClassDB::bind_method(D_METHOD("set_sample_period", "seconds"), &DisplayXRAutoConvergence::set_sample_period);
	ClassDB::bind_method(D_METHOD("get_sample_period"), &DisplayXRAutoConvergence::get_sample_period);
	ClassDB::bind_method(D_METHOD("set_percentile", "value"), &DisplayXRAutoConvergence::set_percentile);
	ClassDB::bind_method(D_METHOD("get_percentile"), &DisplayXRAutoConvergence::get_percentile);
	ClassDB::bind_method(D_METHOD("set_blend", "value"), &DisplayXRAutoConvergence::set_blend);
	ClassDB::bind_method(D_METHOD("get_blend"), &DisplayXRAutoConvergence::get_blend);
	ClassDB::bind_method(D_METHOD("set_dead_band", "value"), &DisplayXRAutoConvergence::set_dead_band);
	ClassDB::bind_method(D_METHOD("get_dead_band"), &DisplayXRAutoConvergence::get_dead_band);

	ClassDB::bind_method(D_METHOD("reset_convergence"), &DisplayXRAutoConvergence::reset_convergence);
	ClassDB::bind_method(D_METHOD("get_source"), &DisplayXRAutoConvergence::get_source);
	ClassDB::bind_method(D_METHOD("is_driving"), &DisplayXRAutoConvergence::is_driving);
	ClassDB::bind_method(D_METHOD("is_holding"), &DisplayXRAutoConvergence::is_holding);
	ClassDB::bind_method(D_METHOD("get_convergence_distance"), &DisplayXRAutoConvergence::get_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_target_convergence_distance"), &DisplayXRAutoConvergence::get_target_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_stereo_strength"), &DisplayXRAutoConvergence::get_stereo_strength);
	ClassDB::bind_method(D_METHOD("get_authored_convergence_distance"), &DisplayXRAutoConvergence::get_authored_convergence_distance);
	ClassDB::bind_method(D_METHOD("get_authored_ipd_factor"), &DisplayXRAutoConvergence::get_authored_ipd_factor);
	ClassDB::bind_method(D_METHOD("get_near_disparity_percent"), &DisplayXRAutoConvergence::get_near_disparity_percent);
	ClassDB::bind_method(D_METHOD("get_far_disparity_percent"), &DisplayXRAutoConvergence::get_far_disparity_percent);
	ClassDB::bind_method(D_METHOD("get_front_cap_percent"), &DisplayXRAutoConvergence::get_front_cap_percent);
	ClassDB::bind_method(D_METHOD("get_behind_cap_percent"), &DisplayXRAutoConvergence::get_behind_cap_percent);
	ClassDB::bind_method(D_METHOD("get_confidence"), &DisplayXRAutoConvergence::get_confidence);
	ClassDB::bind_method(D_METHOD("get_valid_samples"), &DisplayXRAutoConvergence::get_valid_samples);
	ClassDB::bind_method(D_METHOD("get_total_samples"), &DisplayXRAutoConvergence::get_total_samples);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "mode", PROPERTY_HINT_ENUM, "Auto,Depth,Raycast,Target"), "set_mode", "get_mode");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_target", "get_target");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "drive_stereo_strength"), "set_drive_stereo_strength", "get_drive_stereo_strength");
	ADD_GROUP("Convergence", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "min_convergence_distance", PROPERTY_HINT_RANGE, "0.1,100,0.01,or_greater,suffix:m"), "set_min_convergence_distance", "get_min_convergence_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "max_convergence_distance", PROPERTY_HINT_RANGE, "0.1,1000,0.1,or_greater,suffix:m"), "set_max_convergence_distance", "get_max_convergence_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "time_constant", PROPERTY_HINT_RANGE, "0.2,5,0.01,suffix:s"), "set_time_constant", "get_time_constant");
	ADD_GROUP("Comfort", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "depth_scale", PROPERTY_HINT_RANGE, "0.05,1,0.01"), "set_depth_scale", "get_depth_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "front_cap_degrees", PROPERTY_HINT_RANGE, "0.05,3,0.01,degrees"), "set_front_cap_degrees", "get_front_cap_degrees");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "behind_cap_degrees", PROPERTY_HINT_RANGE, "0.05,3,0.01,degrees"), "set_behind_cap_degrees", "get_behind_cap_degrees");
	ADD_GROUP("Sampling", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS), "set_collision_mask", "get_collision_mask");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ignore_nearer_than", PROPERTY_HINT_RANGE, "0,10,0.01,or_greater,suffix:m"), "set_ignore_nearer_than", "get_ignore_nearer_than");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "raycast_max_distance", PROPERTY_HINT_RANGE, "0.1,10000,0.1,or_greater,suffix:m"), "set_raycast_max_distance", "get_raycast_max_distance");
	ADD_GROUP("Advanced", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sample_period", PROPERTY_HINT_RANGE, "0.05,1,0.01,suffix:s"), "set_sample_period", "get_sample_period");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "percentile", PROPERTY_HINT_RANGE, "50,95,0.1"), "set_percentile", "get_percentile");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "blend", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_blend", "get_blend");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "dead_band", PROPERTY_HINT_RANGE, "0,0.2,0.001"), "set_dead_band", "get_dead_band");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "ray_columns", PROPERTY_HINT_RANGE, "3,24,1"), "set_ray_columns", "get_ray_columns");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "ray_rows", PROPERTY_HINT_RANGE, "3,24,1"), "set_ray_rows", "get_ray_rows");

	BIND_ENUM_CONSTANT(MODE_AUTO);
	BIND_ENUM_CONSTANT(MODE_DEPTH);
	BIND_ENUM_CONSTANT(MODE_RAYCAST);
	BIND_ENUM_CONSTANT(MODE_TARGET);
	BIND_ENUM_CONSTANT(SOURCE_NONE);
	BIND_ENUM_CONSTANT(SOURCE_DEPTH);
	BIND_ENUM_CONSTANT(SOURCE_RAYCAST);
	BIND_ENUM_CONSTANT(SOURCE_TARGET);
}

void DisplayXRAutoConvergence::_validate_property(PropertyInfo &p_property) const {
	// As Unity's inspector: the target only in Target mode, the ray settings
	// only where rays are cast.
	if (p_property.name == StringName("target")) {
		if (mode != MODE_TARGET) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
	} else if (p_property.name == StringName("collision_mask") || p_property.name == StringName("ignore_nearer_than") ||
			p_property.name == StringName("raycast_max_distance")) {
		if (mode == MODE_TARGET) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
	}
}

PackedStringArray DisplayXRAutoConvergence::_get_configuration_warnings() const {
	PackedStringArray warnings;
	const Node *parent = get_parent();
	if (!Object::cast_to<DisplayXRCamera>(parent)) {
		if (Object::cast_to<DisplayXRDisplay>(parent)) {
			warnings.push_back("This is a display-centric rig: its screen plane is the authored virtual display, so there is nothing to converge. Auto-convergence does nothing here.");
		} else {
			warnings.push_back("Auto-convergence drives a camera-centric rig: make this node a child of a DisplayXRCamera.");
		}
	}
	if (mode == MODE_DEPTH) {
		warnings.push_back("Godot has no Depth source yet: this mode casts physics rays, as Raycast does. Only geometry with collision shapes is seen.");
	} else if (mode == MODE_TARGET && target.is_empty()) {
		warnings.push_back("Target mode: set target to the Node3D to converge on.");
	}
	return warnings;
}

void DisplayXRAutoConvergence::_notification(int p_what) {
	if (p_what == NOTIFICATION_PARENTED || p_what == NOTIFICATION_UNPARENTED) {
		update_configuration_warnings();
		return;
	}
	if (Engine::get_singleton()->is_editor_hint()) {
		return; // runs in the game only
	}
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE:
		case NOTIFICATION_ENABLED:
			bind();
			break;
		case NOTIFICATION_EXIT_TREE:
		case NOTIFICATION_DISABLED:
			// The authored values go back (Unity's OnDisable).
			unbind();
			break;
		case NOTIFICATION_UNPAUSED:
			// Nothing moved while paused: no catch-up step.
			last_process_time = -1.0;
			break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS:
			sample();
			break;
		case NOTIFICATION_INTERNAL_PROCESS:
			follow();
			break;
		default:
			break;
	}
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

void DisplayXRAutoConvergence::set_mode(Mode p_mode) {
	mode = (Mode)std::clamp((int)p_mode, (int)MODE_AUTO, (int)MODE_TARGET);
	notify_property_list_changed();
	update_configuration_warnings();
}

void DisplayXRAutoConvergence::set_target(const NodePath &p_target) {
	target = p_target;
	update_configuration_warnings();
}

void DisplayXRAutoConvergence::set_min_convergence_distance(float p_value) {
	min_convergence_distance = std::max(p_value, 0.1f);
	if (max_convergence_distance < min_convergence_distance) {
		max_convergence_distance = min_convergence_distance;
	}
}

void DisplayXRAutoConvergence::set_max_convergence_distance(float p_value) {
	max_convergence_distance = std::max(std::max(p_value, 0.1f), min_convergence_distance);
}

void DisplayXRAutoConvergence::set_time_constant(float p_seconds) {
	time_constant = std::clamp(p_seconds, 0.2f, 5.0f);
}

void DisplayXRAutoConvergence::set_depth_scale(float p_value) {
	depth_scale = std::clamp(p_value, 0.05f, 1.0f);
}

void DisplayXRAutoConvergence::set_front_cap_degrees(float p_degrees) {
	front_cap_degrees = std::clamp(p_degrees, 0.05f, 3.0f);
}

void DisplayXRAutoConvergence::set_behind_cap_degrees(float p_degrees) {
	behind_cap_degrees = std::clamp(p_degrees, 0.05f, 3.0f);
}

void DisplayXRAutoConvergence::set_ignore_nearer_than(float p_value) {
	ignore_nearer_than = std::max(p_value, 0.0f);
}

void DisplayXRAutoConvergence::set_raycast_max_distance(float p_value) {
	raycast_max_distance = std::max(p_value, 0.1f);
}

void DisplayXRAutoConvergence::set_ray_columns(int p_value) {
	ray_columns = std::clamp(p_value, 3, MAX_RAY_GRID);
}

void DisplayXRAutoConvergence::set_ray_rows(int p_value) {
	ray_rows = std::clamp(p_value, 3, MAX_RAY_GRID);
}

void DisplayXRAutoConvergence::set_sample_period(float p_seconds) {
	sample_period = std::clamp(p_seconds, 0.05f, 1.0f);
}

void DisplayXRAutoConvergence::set_percentile(float p_value) {
	percentile = std::clamp(p_value, 50.0f, 95.0f);
}

void DisplayXRAutoConvergence::set_blend(float p_value) {
	blend = std::clamp(p_value, 0.0f, 1.0f);
}

void DisplayXRAutoConvergence::set_dead_band(float p_value) {
	dead_band = std::clamp(p_value, 0.0f, 0.2f);
}

void DisplayXRAutoConvergence::reset_convergence() {
	convergence.snap_next(); // (strength: a cap still bites at once, and still recovers slowly)
	next_sample_time = 0.0;
	last_clump_q = -1.0f;
}

float DisplayXRAutoConvergence::get_convergence_distance() const {
	return distance_of(convergence.x);
}

float DisplayXRAutoConvergence::get_target_convergence_distance() const {
	return distance_of(convergence.target);
}

// ---------------------------------------------------------------------------
// Binding to the rig
// ---------------------------------------------------------------------------

void DisplayXRAutoConvergence::bind() {
	unbind();
	rig = Object::cast_to<DisplayXRCamera>(get_parent());
	if (!rig) {
		if (!warned_no_rig) {
			warned_no_rig = true;
			dxr::log_warn("DisplayXRAutoConvergence '", get_name(), "' is not a child of a DisplayXRCamera and does nothing. ",
					"It drives the camera-centric rig only; a display-centric rig's screen plane is the authored display.");
		}
		return;
	}
	if (ray_query.is_null()) {
		ray_query.instantiate();
		// As Unity's rays: no triggers (areas), no back faces.
		ray_query->set_collide_with_areas(false);
		ray_query->set_hit_back_faces(false);
		ray_result.instantiate();
	}

	authored_distance = rig->get_convergence_distance();
	authored_ipd = rig->get_ipd_factor();
	wrote_distance = wrote_ipd = false;
	convergence.reset(inverse_of(authored_distance));
	strength.reset(authored_ipd);
	stereo_strength = authored_ipd;
	next_sample_time = 0.0;
	last_process_time = -1.0;
	last_clump_q = -1.0f;
	near_q = far_q = 0.0f;
	have_extremes = false;
	target_cached = ObjectID();
	target_geometry.clear();
	was_gated = true;
	source = SOURCE_NONE;
	driving = holding = false;
	set_process_internal(true);
	set_physics_process_internal(true);
}

void DisplayXRAutoConvergence::unbind() {
	// Put the authored values back, unless someone else has written the field
	// since this node's last write: theirs stands.
	if (rig) {
		if (wrote_distance && rig->get_convergence_distance() == written_distance) {
			rig->set_convergence_distance(authored_distance);
		}
		if (wrote_ipd && rig->get_ipd_factor() == written_ipd) {
			rig->set_ipd_factor(authored_ipd);
		}
	}
	rig = nullptr;
	wrote_distance = wrote_ipd = false;
	driving = false;
	source = SOURCE_NONE;
	set_process_internal(false);
	set_physics_process_internal(false);
}

bool DisplayXRAutoConvergence::update_gate() {
	// The rig's own push: DisplayXR runs and this rig is the current camera.
	// Otherwise hold: write nothing, sample nothing.
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!rig || !rig->is_xr_active() || !rig->is_current() || !xr || !xr->is_session_running()) {
		driving = false;
		was_gated = true;
		return false;
	}
	if (was_gated) {
		// (Re)activated: sample at once.
		was_gated = false;
		next_sample_time = 0.0;
	}
	return true;
}

double DisplayXRAutoConvergence::real_seconds() const {
	// Real time, as Unity's unscaled time: Engine.time_scale does not slow it.
	return (double)Time::get_singleton()->get_ticks_usec() * 1.0e-6;
}

// The disparity model for this frame: the caps and k.
//
// Caps are physical angles at the viewer, so they become a fraction of the
// view through the physical width of what the view is shown on: the game
// window's share of the panel (the runtime presents into a child window over
// its client area), else the whole display. The viewing distance is the
// display's nominal one (a cap that follows the head makes the picture
// breathe).
//
// k in rig units. Camera3D drops the node's scale (its camera transform is
// orthonormal) and the runtime places the eyes in metres, so the rig's units
// are world units: Unity's rig scale (lossyScale) is 1 here.
void DisplayXRAutoConvergence::refresh_model() {
	float view_distance = 0.0f;
	float view_width = 0.0f;
	if (const DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
		const dxr::DisplayInfo &info = xr->get_native_display_info();
		if (info.valid) {
			view_distance = info.nominal_viewer.z;
			view_width = info.width_m;
			const Window *root = get_tree()->get_root();
			const int window_width = root ? root->get_size().x : 0;
			// Borderless fullscreen is 2 px wider than the monitor: the whole display.
			if (info.width_m > 0.0f && info.pixel_width > 0 && window_width > 0 && (uint32_t)window_width < info.pixel_width) {
				view_width = info.width_m * (float)window_width / (float)info.pixel_width;
			}
		}
	}
	cap_front = depth_scale * ac::cap_fraction_from_degrees(front_cap_degrees, view_distance, view_width);
	cap_behind = depth_scale * ac::cap_fraction_from_degrees(behind_cap_degrees, view_distance, view_width);
	front_cap_percent = 100.0f * cap_front;
	behind_cap_percent = 100.0f * cap_behind;

	// The canvas's shape on the screen: its 2D units need not have the
	// window's aspect (Godot's swapchain on the OpenXR module path).
	const Viewport *viewport = rig->get_viewport();
	const Vector2 size = viewport ? viewport->get_screen_transform().basis_xform(rig->get_view_canvas().size) : Vector2();
	view_aspect = size.y > 0.0f && size.x / size.y > 0.01f ? size.x / size.y : 16.0f / 9.0f;
	const float tan_half_h = std::tan(rig->get_vertical_fov() * 0.5f * (float)(Math::PI / 180.0)) * view_aspect;
	k = ac::disparity_scale(ac::NOMINAL_IPD_M, tan_half_h);
}

// ---------------------------------------------------------------------------
// Sampling (physics frame: the space state is safe to query there)
// ---------------------------------------------------------------------------

void DisplayXRAutoConvergence::sample() {
	if (!update_gate()) {
		return;
	}
	const double now = real_seconds();
	if (now < next_sample_time) {
		return;
	}
	next_sample_time = now + sample_period;
	refresh_model();

	float screen_q = 0.0f;
	bool measured = false;
	if (mode == MODE_TARGET) {
		measured = measure_target(screen_q);
		source = SOURCE_TARGET;
	} else {
		// Godot has no depth grid: Auto falls back to rays as Unity's does
		// without one, and Depth says so once.
		if (mode == MODE_DEPTH && !warned_no_depth) {
			warned_no_depth = true;
			dxr::log_warn("DisplayXRAutoConvergence '", get_name(), "': Godot has no Depth source yet, so it samples with physics rays (Raycast).");
		}
		measured = measure_rays(screen_q);
		source = SOURCE_RAYCAST;
	}
	holding = !measured;
	if (measured) {
		feed(screen_q);
	}
}

// A confident measurement: clamp it and hand it to the follower. (The
// strength needs no feeding: it is bounded every frame in follow().)
void DisplayXRAutoConvergence::feed(float p_screen_q) {
	const float q_min = 1.0f / std::max(max_convergence_distance, min_convergence_distance);
	const float q_max = 1.0f / std::max(min_convergence_distance, 0.1f);
	const float screen_q = std::clamp(p_screen_q, q_min, q_max);

	const float kf = k * std::max(authored_ipd, 0.05f);
	const float deadband_q = kf > 0.0f ? dead_band * (cap_front + cap_behind) / kf : 0.0f;
	convergence.measure(screen_q, deadband_q);
}

bool DisplayXRAutoConvergence::measure_rays(float &r_screen_q) {
	r_screen_q = 0.0f;
	// The grid spans what the views frame: the display zone, if there is one.
	const Rect2 canvas = rig->get_view_canvas();
	const Vector2 size = canvas.size;
	if (size.x <= 0.0f || size.y <= 0.0f) {
		return false;
	}
	Ref<World3D> world = rig->get_world_3d();
	PhysicsDirectSpaceState3D *space = world.is_valid() ? world->get_direct_space_state() : nullptr;
	if (!space) {
		return false;
	}
	const int cols = std::clamp(ray_columns, 1, MAX_RAY_GRID);
	int rows = std::clamp(ray_rows, 1, MAX_RAY_GRID);
	while (cols * rows > MAX_SAMPLES) {
		rows--;
	}

	// As Unity's: the rays leave the node through the rig's authored frustum
	// (its vertical fov, the canvas's aspect), and depth is measured along
	// its forward axis, where the convergence plane is measured from. Not
	// through the views it renders: those follow the tracked eyes and the
	// convergence this node writes, so the grid would move with the head and
	// with this node's own output, and the measurement would breathe.
	const Transform3D camera = rig->get_camera_transform();
	const Vector3 forward = -camera.basis.get_column(2);
	const Vector3 origin = camera.origin;
	const float tan_v = std::tan(rig->get_vertical_fov() * 0.5f * (float)(Math::PI / 180.0));
	const float tan_h = tan_v * view_aspect;
	const float near_limit = ignore_nearer_than;
	constexpr float MASKED = std::numeric_limits<float>::quiet_NaN();
	ray_query->set_collision_mask(collision_mask);
	ray_query->set_from(origin);

	int n = 0;
	for (int r = 0; r < rows; r++) {
		const float v = (r + 0.5f) / rows; // 0 = bottom
		for (int c = 0; c < cols; c++) {
			const float u = (c + 0.5f) / cols;
			const Vector3 direction = camera.basis.xform(Vector3((2.0f * u - 1.0f) * tan_h, (2.0f * v - 1.0f) * tan_v, -1.0f)).normalized();
			ray_query->set_to(origin + direction * raycast_max_distance);
			float q = 0.0f; // a miss is sky
			if (space->intersect_ray_into(ray_query, ray_result)) {
				const float d = (ray_result->get_position() - camera.origin).dot(forward);
				q = (d <= 1e-6f || d < near_limit) ? MASKED : 1.0f / d;
			}
			sample_q[n] = q;
			sample_u[n] = u;
			sample_v[n] = v;
			n++;
		}
	}
	return estimate(n, r_screen_q);
}

bool DisplayXRAutoConvergence::estimate(int p_count, float &r_screen_q) {
	ac::Params params;
	params.percentile = percentile;
	params.blend = blend;
	params.prefer_q = last_clump_q;
	const float histogram_max = 1.0f / std::max(min_convergence_distance, 0.1f);
	ac::Estimate est;
	const bool ok = ac::estimate_screen_plane(sample_q.data(), sample_u.data(), sample_v.data(), p_count, histogram_max, params, workspace, est);
	confidence = est.confidence;
	valid_samples = est.valid_samples;
	total_samples = est.samples;
	r_screen_q = est.screen_q;
	// The content extremes count whenever there were samples, also when the
	// screen plane is not confident enough to move: the caps must see a small
	// near intruder while the convergence holds.
	if (est.samples > 0) {
		near_q = est.near_q;
		far_q = est.far_q;
		have_extremes = true;
	}
	if (!ok) {
		return false;
	}
	last_clump_q = est.clump_q;
	return true;
}

void DisplayXRAutoConvergence::collect_geometry(Node *p_node) {
	if (const GeometryInstance3D *geometry = Object::cast_to<GeometryInstance3D>(p_node)) {
		target_geometry.push_back(ObjectID(geometry->get_instance_id()));
	}
	const int count = p_node->get_child_count();
	for (int i = 0; i < count; i++) {
		collect_geometry(p_node->get_child(i));
	}
}

bool DisplayXRAutoConvergence::measure_target(float &r_screen_q) {
	r_screen_q = 0.0f;
	Node3D *node = target.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(target));
	if (!node) {
		return false;
	}
	const ObjectID id(node->get_instance_id());
	if (id != target_cached) {
		// Once per target (Unity's renderers under the target).
		target_cached = id;
		target_geometry.clear();
		collect_geometry(node);
	}

	const Transform3D camera = rig->get_camera_transform();
	const Vector3 forward = -camera.basis.get_column(2);
	Vector3 centre = node->get_global_position();
	float reach = 0.0f; // half-depth of the bounds along the view axis
	// The union of the visible geometry under the target (a character is many).
	AABB bounds;
	bool have_bounds = false;
	for (const ObjectID &geometry_id : target_geometry) {
		const GeometryInstance3D *geometry = Object::cast_to<GeometryInstance3D>(ObjectDB::get_instance((uint64_t)geometry_id));
		if (!geometry || !geometry->is_visible_in_tree()) {
			continue;
		}
		const AABB box = geometry->get_global_transform().xform(geometry->get_aabb());
		if (!have_bounds) {
			bounds = box;
			have_bounds = true;
		} else {
			bounds.merge_with(box);
		}
	}
	if (have_bounds) {
		centre = bounds.get_center();
		const Vector3 e = bounds.size * 0.5f;
		reach = std::abs(e.x * forward.x) + std::abs(e.y * forward.y) + std::abs(e.z * forward.z);
	}
	const float d = (centre - camera.origin).dot(forward);
	if (d <= 1e-4f) {
		return false; // behind the camera: hold
	}
	r_screen_q = 1.0f / d;
	near_q = 1.0f / std::max(d - reach, 1e-4f);
	far_q = 1.0f / (d + reach);
	have_extremes = true;
	confidence = 1.0f;
	valid_samples = total_samples = 1;
	return true;
}

// ---------------------------------------------------------------------------
// Following and writing (process frame)
// ---------------------------------------------------------------------------

void DisplayXRAutoConvergence::follow() {
	const double now = real_seconds();
	const float dt = last_process_time < 0.0 ? 0.0f : (float)(now - last_process_time);
	last_process_time = now;
	if (!rig) {
		return;
	}
	// The disparity model assumes the eye separation does not change with the
	// convergence; with scale_depth_with_convergence it does. Checked every
	// frame, so turning the option on later still warns (once).
	if (!warned_depth_scaling && rig->get_scale_depth_with_convergence()) {
		warned_depth_scaling = true;
		dxr::log_warn("DisplayXRAutoConvergence '", get_name(), "' assumes a fixed eye separation, but its DisplayXRCamera has ",
				"scale_depth_with_convergence on, so the comfort caps are approximate. Turn the option off on this rig for exact caps.");
	}

	// A value in the rig that is not the one written here was set by someone
	// else (the inspector, an app slider): it is the new authored value.
	const float rig_distance = rig->get_convergence_distance();
	if (!wrote_distance || rig_distance != written_distance) {
		authored_distance = rig_distance;
	}
	const float rig_ipd = rig->get_ipd_factor();
	if (!wrote_ipd || rig_ipd != written_ipd) {
		authored_ipd = rig_ipd;
	}

	if (!update_gate()) {
		return;
	}
	refresh_model();

	// The rig pushes its values in its own process, before this child's: what
	// is written here reaches the views one frame later.
	float inv;
	if (convergence.have) {
		driving = true;
		inv = std::clamp(convergence.step(dt, time_constant), 0.0f, MAX_INVERSE_DISTANCE);
		rig->set_convergence_distance(distance_of(inv));
		written_distance = rig->get_convergence_distance();
		wrote_distance = true;
	} else {
		// Nothing confident yet: the authored convergence stands. The caps
		// still apply to it once a sample has reported what is in the frame.
		driving = false;
		inv = std::clamp(inverse_of(authored_distance), 0.0f, MAX_INVERSE_DISTANCE);
	}

	if (drive_stereo_strength) {
		// One state for the delivered strength: the caps, at the convergence
		// delivered this frame, push it down at once; it comes back only
		// gradually, at the follower's time constant.
		const float bound = have_extremes
				? ac::strength_for_caps(k, authored_ipd, inv, near_q, far_q, cap_front, cap_behind)
				: authored_ipd;
		const float f = strength.step(dt, time_constant, authored_ipd, bound);
		if (have_extremes || wrote_ipd) {
			rig->set_ipd_factor(f);
			written_ipd = rig->get_ipd_factor();
			wrote_ipd = true;
		}
		stereo_strength = f;
	} else if (wrote_ipd) {
		// Strength driving was switched off: hand the authored value back once.
		if (rig->get_ipd_factor() == written_ipd) {
			rig->set_ipd_factor(authored_ipd);
		}
		wrote_ipd = false;
		strength.reset(authored_ipd);
		stereo_strength = authored_ipd;
	} else {
		strength.reset(authored_ipd);
		stereo_strength = authored_ipd;
	}

	near_disparity_percent = 100.0f * ac::disparity(k, stereo_strength, inv, near_q);
	far_disparity_percent = 100.0f * ac::disparity(k, stereo_strength, inv, far_q);
}
