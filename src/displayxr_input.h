// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Hands and controllers on the plugin's own session, the Godot side: what
// dxr::Input reads each frame, published through Godot's XR trackers so the
// standard nodes work (XRController3D, XRNode3D, XRHandModifier3D):
//
//   "left_hand" / "right_hand"      XRControllerTracker: poses "default"
//                                   (= aim), "aim", "grip", and "tip" with the
//                                   stylus; inputs under Godot's usual names
//   "/user/hand_tracker/left|right" XRHandTracker: joints, radii, flags,
//                                   pose "default" (the palm)
//
// The same tracker, pose and joint conventions as Godot's OpenXR module, so a
// scene moves between the two paths unchanged.
//
// Placement: the runtime returns everything in the rig frame (the rig node's
// space). The current rig node pushes its transform relative to its
// XROrigin3D each frame (set_rig_transform), and each pose is published as
// that transform times the rig-frame pose, undone by XRServer's world scale
// and reference frame (which XRPose applies again). An XRNode3D under the
// rig's XROrigin3D then lands on the real hand or device.
//
// Not used on Godot's OpenXR module: Godot's own action map and hand tracking
// serve these trackers there.

#pragma once

#include "dxr_input.h"

#include <godot_cpp/classes/xr_controller_tracker.hpp>
#include <godot_cpp/classes/xr_hand_tracker.hpp>
#include <godot_cpp/variant/string_name.hpp>
#include <godot_cpp/variant/transform3d.hpp>

#include <vector>

namespace godot {

class DisplayXRInput {
public:
	static constexpr const char *SETTING_HAND_TRACKING = "displayxr/input/hand_tracking";
	static constexpr const char *SETTING_CONTROLLERS = "displayxr/input/controllers";

	// The one the interface owns, for the rig nodes (null before it exists).
	static DisplayXRInput *get_singleton() { return singleton; }

	DisplayXRInput();
	~DisplayXRInput();

	static void register_project_settings();

	// Before xrCreateInstance: reads the project settings and adds the
	// optional extensions the runtime offers to r_names.
	void add_instance_extensions(PFN_xrGetInstanceProcAddr p_gipa, std::vector<const char *> &r_names);
	// Once the session exists: OpenXR objects and the Godot trackers.
	void start(PFN_xrGetInstanceProcAddr p_gipa, const dxr::Session &p_session);
	// Before the session goes: removes the trackers, destroys the OpenXR objects.
	void stop();
	// Each frame, right after the views were located with p_rig.
	void update(const dxr::Session &p_session, const dxr::RigParams &p_rig);

	// From the current rig node each frame: its transform relative to its
	// XROrigin3D (its global transform when it has none).
	void set_rig_transform(const Transform3D &p_rig_in_origin);

	// XRInterface::trigger_haptic_pulse for "left_hand" / "right_hand".
	void trigger_haptic_pulse(const StringName &p_tracker_name, double p_frequency, double p_amplitude, double p_duration_sec);

private:
	static DisplayXRInput *singleton;

	// Built once: StringName from a C string costs a lookup.
	struct Names {
		StringName left_hand, right_hand;
		StringName left_hand_tracker, right_hand_tracker;
		// Poses.
		StringName pose_default, pose_aim, pose_grip, pose_tip;
		// Inputs, Godot's usual names (its default action map).
		StringName trigger, trigger_click, select_button, menu_button, grip, grip_click, ax_button, by_button;
		// Inputs, the stylus's own.
		StringName tip_force, middle_force, front_click, front_double_tap, back_click, back_double_tap, docked;
	};

	void publish();
	void publish_controller(int p_hand, const Transform3D &p_to_tracker, real_t p_inv_world_scale);
	void publish_hand(int p_hand, const Transform3D &p_to_tracker, real_t p_inv_world_scale);
	void publish_pose(XRControllerTracker *p_tracker, const StringName &p_name, const dxr::InputPose &p_pose,
			const Transform3D &p_to_tracker, real_t p_inv_world_scale);

	dxr::Input input;
	Names names;
	bool started = false;
	Ref<XRControllerTracker> controllers[2];
	Ref<XRHandTracker> hands[2];
	uint32_t published_profile_generation = 0;
	Transform3D rig_transform;
};

} // namespace godot
