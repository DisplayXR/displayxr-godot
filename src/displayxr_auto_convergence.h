// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRAutoConvergence: auto-convergence for the camera-centric rig, the
// Godot port of the Unity plugin's DisplayXRAutoConvergence. A child node of
// a DisplayXRCamera; it keeps the zero-parallax "screen" plane on the subject
// while the camera moves, and (drive_stereo_strength) lowers the stereo
// strength so the sampled scene stays inside the comfort caps.
//
// It writes only the rig's own convergence_distance and ipd_factor, every
// frame, so they reach the runtime through the rig's normal push. The
// authored values are remembered and put back when the node leaves the tree
// or is disabled (process_mode); a value someone else writes into the rig
// while it runs becomes the new authored value. While it runs, the rig's
// fields hold the delivered values: settings code should read
// get_authored_ipd_factor() / get_authored_convergence_distance().
//
// Where the screen plane goes: the blend of the centre-weighted 80th
// percentile of nearness (1 / depth) and the dominant depth clump outside the
// far background (dxr_auto_convergence_math.h). Samples come from a grid of
// physics rays through the rig's stereo frustum (Raycast), or from a Node3D
// and the bounds of its geometry (Target). Godot has no Depth source yet:
// Depth and Auto sample with rays.
//
// Cuts are not detected: call reset_convergence() after a teleport, a cut or
// a scene load, so the next sample is followed over a few frames instead of
// over the slow time constant.

#pragma once

#include "dxr_auto_convergence_math.h"

#include <godot_cpp/classes/node.hpp>
#include <godot_cpp/classes/physics_intersect_ray_result3d.hpp>
#include <godot_cpp/classes/physics_ray_query_parameters3d.hpp>
#include <godot_cpp/variant/node_path.hpp>

#include <vector>

namespace godot {

class DisplayXRCamera;

class DisplayXRAutoConvergence : public Node {
	GDCLASS(DisplayXRAutoConvergence, Node);

public:
	// Where the depth samples come from.
	enum Mode {
		MODE_AUTO, // scene depth where available, else rays (rays in Godot)
		MODE_DEPTH, // the depth buffer (not in Godot yet: rays, with a warning)
		MODE_RAYCAST, // physics rays through a grid over the view
		MODE_TARGET, // a Node3D, or the bounds of the geometry under it
	};

	// What supplied the last sample.
	enum Source {
		SOURCE_NONE,
		SOURCE_DEPTH,
		SOURCE_RAYCAST,
		SOURCE_TARGET,
	};

	DisplayXRAutoConvergence();

	PackedStringArray _get_configuration_warnings() const override;

	void set_mode(Mode p_mode);
	Mode get_mode() const { return mode; }
	void set_target(const NodePath &p_target);
	NodePath get_target() const { return target; }
	void set_drive_stereo_strength(bool p_enabled) { drive_stereo_strength = p_enabled; }
	bool get_drive_stereo_strength() const { return drive_stereo_strength; }
	void set_min_convergence_distance(float p_value);
	float get_min_convergence_distance() const { return min_convergence_distance; }
	void set_max_convergence_distance(float p_value);
	float get_max_convergence_distance() const { return max_convergence_distance; }
	void set_time_constant(float p_seconds);
	float get_time_constant() const { return time_constant; }
	void set_depth_scale(float p_value);
	float get_depth_scale() const { return depth_scale; }
	void set_front_cap_degrees(float p_degrees);
	float get_front_cap_degrees() const { return front_cap_degrees; }
	void set_behind_cap_degrees(float p_degrees);
	float get_behind_cap_degrees() const { return behind_cap_degrees; }
	void set_collision_mask(uint32_t p_mask) { collision_mask = p_mask; }
	uint32_t get_collision_mask() const { return collision_mask; }
	void set_ignore_nearer_than(float p_value);
	float get_ignore_nearer_than() const { return ignore_nearer_than; }
	void set_raycast_max_distance(float p_value);
	float get_raycast_max_distance() const { return raycast_max_distance; }
	void set_ray_columns(int p_value);
	int get_ray_columns() const { return ray_columns; }
	void set_ray_rows(int p_value);
	int get_ray_rows() const { return ray_rows; }
	void set_sample_period(float p_seconds);
	float get_sample_period() const { return sample_period; }
	void set_percentile(float p_value);
	float get_percentile() const { return percentile; }
	void set_blend(float p_value);
	float get_blend() const { return blend; }
	void set_dead_band(float p_value);
	float get_dead_band() const { return dead_band; }

	// Follow the next sample fast (a ramp of a few frames, never a one-frame
	// snap) and take it as soon as possible.
	void reset_convergence();

	// Read-only state. Distances are in world units, 0 = infinity (as the
	// rig's convergence_distance).
	Source get_source() const { return source; }
	// Driving the rig: its session runs, it is the current camera, and a
	// confident sample came in.
	bool is_driving() const { return driving; }
	// The last sample was rejected; the previous target is held.
	bool is_holding() const { return holding; }
	float get_convergence_distance() const;
	float get_target_convergence_distance() const;
	float get_stereo_strength() const { return stereo_strength; }
	float get_authored_convergence_distance() const { return authored_distance; }
	float get_authored_ipd_factor() const { return authored_ipd; }
	// Estimated disparity of the nearest / farthest content (2nd / 98th
	// percentile) at the delivered settings, percent of the view width;
	// negative in front of the screen. The caps in the same unit.
	float get_near_disparity_percent() const { return near_disparity_percent; }
	float get_far_disparity_percent() const { return far_disparity_percent; }
	float get_front_cap_percent() const { return front_cap_percent; }
	float get_behind_cap_percent() const { return behind_cap_percent; }
	float get_confidence() const { return confidence; }
	int get_valid_samples() const { return valid_samples; }
	int get_total_samples() const { return total_samples; }

protected:
	static void _bind_methods();
	void _notification(int p_what);
	void _validate_property(PropertyInfo &p_property) const;

private:
	// Unity's sample buffer size (a 32 x 32 depth grid); the ray grid is at
	// most 24 x 24.
	static constexpr int MAX_SAMPLES = 32 * 32;

	void bind();
	void unbind();
	bool update_gate();
	void refresh_model();
	void sample(); // physics frame
	void follow(); // process frame
	void feed(float p_screen_q);
	bool measure_rays(float &r_screen_q);
	bool measure_target(float &r_screen_q);
	bool estimate(int p_count, float &r_screen_q);
	void collect_geometry(Node *p_node);
	double real_seconds() const;

	// Settings (Unity's defaults).
	Mode mode = MODE_AUTO;
	NodePath target;
	bool drive_stereo_strength = true;
	float min_convergence_distance = 0.3f;
	float max_convergence_distance = 100.0f;
	float time_constant = 1.2f;
	float depth_scale = 1.0f;
	float front_cap_degrees = dxr::auto_convergence::DEFAULT_FRONT_CAP_DEGREES;
	float behind_cap_degrees = dxr::auto_convergence::DEFAULT_BEHIND_CAP_DEGREES;
	uint32_t collision_mask = 0xFFFFFFFF;
	float ignore_nearer_than = 0.0f;
	float raycast_max_distance = 1000.0f;
	int ray_columns = 9;
	int ray_rows = 7;
	float sample_period = 0.15f;
	float percentile = 80.0f;
	float blend = 0.5f;
	float dead_band = 0.02f;

	// The rig: the parent, while in the tree.
	DisplayXRCamera *rig = nullptr;
	bool warned_no_rig = false;
	bool warned_depth_scaling = false;
	bool warned_no_depth = false;

	// The authored rig values, and what this node last wrote (to tell its
	// writes from anyone else's).
	float authored_distance = 0.0f;
	float authored_ipd = 1.0f;
	float written_distance = 0.0f;
	float written_ipd = 0.0f;
	bool wrote_distance = false;
	bool wrote_ipd = false;

	dxr::auto_convergence::Follower convergence; // inverse distance (1/m)
	dxr::auto_convergence::StrengthGovernor strength;
	dxr::auto_convergence::Workspace workspace;
	std::vector<float> sample_q;
	std::vector<float> sample_u;
	std::vector<float> sample_v;
	double next_sample_time = 0.0;
	double last_process_time = -1.0;
	float last_clump_q = -1.0f;
	bool was_gated = true;

	// The disparity model, refreshed every frame: the content extremes of the
	// last sample, the caps (view widths, after depth_scale), k, and the
	// shape of the canvas the views frame (the rays' frustum).
	float near_q = 0.0f;
	float far_q = 0.0f;
	bool have_extremes = false;
	float k = 0.0f;
	float view_aspect = 16.0f / 9.0f;
	float cap_front = 0.0f;
	float cap_behind = 0.0f;

	// Raycast source: reused every sample.
	Ref<PhysicsRayQueryParameters3D> ray_query;
	Ref<PhysicsIntersectRayResult3D> ray_result;

	// Target source: the geometry under the target, gathered once per target.
	ObjectID target_cached;
	std::vector<ObjectID> target_geometry;

	// State.
	Source source = SOURCE_NONE;
	bool driving = false;
	bool holding = false;
	float stereo_strength = 1.0f;
	float near_disparity_percent = 0.0f;
	float far_disparity_percent = 0.0f;
	float front_cap_percent = 0.0f;
	float behind_cap_percent = 0.0f;
	float confidence = 0.0f;
	int valid_samples = 0;
	int total_samples = 0;
};

} // namespace godot

VARIANT_ENUM_CAST(DisplayXRAutoConvergence::Mode);
VARIANT_ENUM_CAST(DisplayXRAutoConvergence::Source);
