// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_input.h"

#include "dxr_settings.h"

#include <godot_cpp/classes/xr_pose.hpp>
#include <godot_cpp/classes/xr_server.hpp>
#include <godot_cpp/core/math.hpp>

using namespace godot;

DisplayXRInput *DisplayXRInput::singleton = nullptr;

namespace {

// Godot's tracker profile while nothing is bound (as its OpenXR module).
const char *const PROFILE_NONE = "/interaction_profiles/none";

Transform3D to_transform(const XrPosef &p_pose, XrSpaceLocationFlags p_flags) {
	Transform3D t;
	if (p_flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) {
		t.basis = Basis(Quaternion(p_pose.orientation.x, p_pose.orientation.y, p_pose.orientation.z, p_pose.orientation.w));
	}
	if (p_flags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
		t.origin = Vector3(p_pose.position.x, p_pose.position.y, p_pose.position.z);
	}
	return t;
}

Vector3 to_vector(const XrVector3f &p_v) {
	return Vector3(p_v.x, p_v.y, p_v.z);
}

// Godot's OpenXR module's rule, so confidence reads the same on both paths.
XRPose::TrackingConfidence confidence_of(XrSpaceLocationFlags p_flags) {
	XRPose::TrackingConfidence confidence = XRPose::XR_TRACKING_CONFIDENCE_NONE;
	if (p_flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) {
		confidence = (p_flags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) ? XRPose::XR_TRACKING_CONFIDENCE_HIGH : XRPose::XR_TRACKING_CONFIDENCE_LOW;
	}
	if (p_flags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
		if (!(p_flags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)) {
			confidence = XRPose::XR_TRACKING_CONFIDENCE_LOW;
		} else if (confidence == XRPose::XR_TRACKING_CONFIDENCE_NONE) {
			confidence = XRPose::XR_TRACKING_CONFIDENCE_HIGH;
		}
	}
	return confidence;
}

} // namespace

DisplayXRInput::DisplayXRInput() {
	names.left_hand = StringName("left_hand");
	names.right_hand = StringName("right_hand");
	names.left_hand_tracker = StringName("/user/hand_tracker/left");
	names.right_hand_tracker = StringName("/user/hand_tracker/right");
	names.pose_default = StringName("default");
	names.pose_aim = StringName("aim");
	names.pose_grip = StringName("grip");
	names.pose_tip = StringName("tip");
	names.trigger = StringName("trigger");
	names.trigger_click = StringName("trigger_click");
	names.select_button = StringName("select_button");
	names.menu_button = StringName("menu_button");
	names.grip = StringName("grip");
	names.grip_click = StringName("grip_click");
	names.ax_button = StringName("ax_button");
	names.by_button = StringName("by_button");
	names.tip_force = StringName("tip_force");
	names.middle_force = StringName("middle_force");
	names.front_click = StringName("front_click");
	names.front_double_tap = StringName("front_double_tap");
	names.back_click = StringName("back_click");
	names.back_double_tap = StringName("back_double_tap");
	names.docked = StringName("docked");
	if (!singleton) {
		singleton = this;
	}
}

DisplayXRInput::~DisplayXRInput() {
	// The interface has stopped us already (its teardown); the OpenXR side
	// cleans up after itself.
	if (singleton == this) {
		singleton = nullptr;
	}
}

void DisplayXRInput::register_project_settings() {
	// On by default, as in the Unity plugin (DisplayXRInput.Enabled,
	// DisplayXRHandTracking.Enabled); the Unreal plugin has no switch.
	dxr::add_setting(SETTING_HAND_TRACKING, true);
	dxr::add_setting(SETTING_CONTROLLERS, true);
}

void DisplayXRInput::add_instance_extensions(PFN_xrGetInstanceProcAddr p_gipa, std::vector<const char *> &r_names) {
	const bool hands = (bool)dxr::get_setting(SETTING_HAND_TRACKING, true);
	const bool controllers = (bool)dxr::get_setting(SETTING_CONTROLLERS, true);
	if (!hands) {
		dxr::log_info("hand tracking is off (", SETTING_HAND_TRACKING, ").");
	}
	if (!controllers) {
		dxr::log_info("controllers are off (", SETTING_CONTROLLERS, ").");
	}
	input.add_instance_extensions(p_gipa, hands, controllers, r_names);
}

void DisplayXRInput::start(PFN_xrGetInstanceProcAddr p_gipa, const dxr::Session &p_session) {
	stop();
	if (!input.start(p_gipa, p_session)) {
		return;
	}
	XRServer *xr_server = XRServer::get_singleton();
	if (!xr_server) {
		input.stop();
		return;
	}
	if (input.has_controllers()) {
		for (int h = 0; h < 2; h++) {
			Ref<XRControllerTracker> tracker;
			tracker.instantiate();
			tracker->set_tracker_name(h == 0 ? names.left_hand : names.right_hand);
			tracker->set_tracker_desc(h == 0 ? "DisplayXR left hand" : "DisplayXR right hand");
			tracker->set_tracker_hand(h == 0 ? XRPositionalTracker::TRACKER_HAND_LEFT : XRPositionalTracker::TRACKER_HAND_RIGHT);
			tracker->set_tracker_profile(PROFILE_NONE);
			xr_server->add_tracker(tracker);
			controllers[h] = tracker;
		}
	}
	if (input.has_hand_trackers()) {
		for (int h = 0; h < 2; h++) {
			Ref<XRHandTracker> tracker;
			tracker.instantiate();
			tracker->set_tracker_name(h == 0 ? names.left_hand_tracker : names.right_hand_tracker);
			tracker->set_tracker_desc(h == 0 ? "DisplayXR left hand tracking" : "DisplayXR right hand tracking");
			tracker->set_tracker_hand(h == 0 ? XRPositionalTracker::TRACKER_HAND_LEFT : XRPositionalTracker::TRACKER_HAND_RIGHT);
			// The runtime reports no data source (XR_EXT_hand_tracking_data_source).
			tracker->set_hand_tracking_source(XRHandTracker::HAND_TRACKING_SOURCE_UNKNOWN);
			tracker->set_has_tracking_data(false);
			xr_server->add_tracker(tracker);
			hands[h] = tracker;
		}
	}
	published_profile_generation = input.get_profile_generation() - 1; // publish the profiles once
	started = true;
	dxr::log_info("XR trackers added:", input.has_controllers() ? " left_hand, right_hand" : "",
			input.has_hand_trackers() ? " /user/hand_tracker/left, /user/hand_tracker/right" : "", ".");
}

void DisplayXRInput::stop() {
	XRServer *xr_server = XRServer::get_singleton();
	for (int h = 0; h < 2; h++) {
		if (xr_server && controllers[h].is_valid()) {
			xr_server->remove_tracker(controllers[h]);
		}
		if (xr_server && hands[h].is_valid()) {
			xr_server->remove_tracker(hands[h]);
		}
		controllers[h].unref();
		hands[h].unref();
	}
	input.stop();
	started = false;
}

void DisplayXRInput::update(const dxr::Session &p_session, const dxr::RigParams &p_rig) {
	if (!started) {
		return;
	}
	input.update(p_session, p_rig);
	publish();
}

void DisplayXRInput::set_rig_transform(const Transform3D &p_rig_in_origin) {
	if (p_rig_in_origin.is_equal_approx(rig_transform)) {
		return;
	}
	rig_transform = p_rig_in_origin;
	// The rig moved after this frame's update (the scene processes after the
	// XR server): placed again, so the trackers follow it this frame.
	if (started) {
		publish();
	}
}

void DisplayXRInput::publish() {
	XRServer *xr_server = XRServer::get_singleton();
	if (!xr_server) {
		return;
	}
	// XRPose gives nodes reference_frame * (pose, origin x world_scale); this
	// is undone here so a node lands at rig_transform * (rig-frame pose).
	const double world_scale = xr_server->get_world_scale();
	const real_t inv_world_scale = world_scale > 0.0 ? (real_t)(1.0 / world_scale) : (real_t)1.0;
	const Transform3D to_tracker = xr_server->get_reference_frame().affine_inverse() * rig_transform;

	if (published_profile_generation != input.get_profile_generation()) {
		published_profile_generation = input.get_profile_generation();
		for (int h = 0; h < 2; h++) {
			if (controllers[h].is_valid()) {
				const char *path = input.get_profile_path(h);
				controllers[h]->set_tracker_profile(path[0] != '\0' ? path : PROFILE_NONE);
			}
		}
	}
	// Joints a runtime could not put in the rig frame are LOCAL-space metres:
	// published as Godot's OpenXR module would, relative to the XROrigin3D.
	const bool hands_in_rig = input.get_frame().hands_in_rig_frame;
	for (int h = 0; h < 2; h++) {
		publish_controller(h, to_tracker, inv_world_scale);
		publish_hand(h, hands_in_rig ? to_tracker : Transform3D(), hands_in_rig ? inv_world_scale : (real_t)1.0);
	}
}

void DisplayXRInput::publish_pose(XRControllerTracker *p_tracker, const StringName &p_name, const dxr::InputPose &p_pose,
		const Transform3D &p_to_tracker, real_t p_inv_world_scale) {
	const XRPose::TrackingConfidence confidence = p_pose.active ? confidence_of(p_pose.flags) : XRPose::XR_TRACKING_CONFIDENCE_NONE;
	if (confidence == XRPose::XR_TRACKING_CONFIDENCE_NONE) {
		p_tracker->invalidate_pose(p_name);
		return;
	}
	Transform3D t = p_to_tracker * to_transform(p_pose.pose, p_pose.flags);
	t.origin *= p_inv_world_scale;
	Vector3 linear;
	Vector3 angular;
	if (p_pose.velocity_flags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) {
		linear = p_to_tracker.basis.xform(to_vector(p_pose.linear_velocity)) * p_inv_world_scale;
	}
	if (p_pose.velocity_flags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
		angular = p_to_tracker.basis.xform(to_vector(p_pose.angular_velocity));
	}
	p_tracker->set_pose(p_name, t, linear, angular, confidence);
}

void DisplayXRInput::publish_controller(int p_hand, const Transform3D &p_to_tracker, real_t p_inv_world_scale) {
	XRControllerTracker *tracker = controllers[p_hand].ptr();
	if (!tracker) {
		return;
	}
	const dxr::ControllerState &c = input.get_frame().controllers[p_hand];

	// The usual names first, so scripts written for Godot's default action
	// map read the stylus too: trigger = the tip (pressure), grip = the
	// middle button (pressure), A/X and B/Y = front and back.
	const bool stylus = c.profile == dxr::INPUT_PROFILE_STYLUS;
	tracker->set_input(names.trigger, stylus ? c.tip_force : (c.select ? 1.0f : 0.0f));
	tracker->set_input(names.trigger_click, c.select);
	tracker->set_input(names.select_button, c.select);
	tracker->set_input(names.menu_button, c.menu);
	if (input.has_stylus_actions()) {
		tracker->set_input(names.grip, c.middle_force);
		tracker->set_input(names.grip_click, c.middle_force >= 0.5f);
		tracker->set_input(names.ax_button, c.front_click);
		tracker->set_input(names.by_button, c.back_click);
		tracker->set_input(names.tip_force, c.tip_force);
		tracker->set_input(names.middle_force, c.middle_force);
		tracker->set_input(names.front_click, c.front_click);
		tracker->set_input(names.front_double_tap, c.front_double_tap);
		tracker->set_input(names.back_click, c.back_click);
		tracker->set_input(names.back_double_tap, c.back_double_tap);
		tracker->set_input(names.docked, c.docked);
	}

	// "default" is the aim pose, as in Godot's default action map.
	publish_pose(tracker, names.pose_default, c.poses[dxr::INPUT_POSE_AIM], p_to_tracker, p_inv_world_scale);
	publish_pose(tracker, names.pose_aim, c.poses[dxr::INPUT_POSE_AIM], p_to_tracker, p_inv_world_scale);
	publish_pose(tracker, names.pose_grip, c.poses[dxr::INPUT_POSE_GRIP], p_to_tracker, p_inv_world_scale);
	if (input.has_stylus_actions()) {
		publish_pose(tracker, names.pose_tip, c.poses[dxr::INPUT_POSE_TIP], p_to_tracker, p_inv_world_scale);
	}
}

void DisplayXRInput::publish_hand(int p_hand, const Transform3D &p_to_tracker, real_t p_inv_world_scale) {
	XRHandTracker *tracker = hands[p_hand].ptr();
	if (!tracker) {
		return;
	}
	const dxr::HandState &hand = input.get_frame().hands[p_hand];
	if (!hand.active) {
		// The joints stay as last set (XRHandModifier3D holds the hand).
		tracker->set_has_tracking_data(false);
		tracker->invalidate_pose(names.pose_default);
		return;
	}

	// Godot's humanoid bone axes (as its OpenXR module): OpenXR +Z (back
	// along the bone) -> -Y, +Y (out of the back of the hand) -> -Z.
	const Quaternion bone_adjustment(0.0, -Math::SQRT12, Math::SQRT12, 0.0);
	for (int joint = 0; joint < XR_HAND_JOINT_COUNT_EXT; joint++) {
		const XrHandJointLocationEXT &location = hand.joints[joint];
		const XrHandJointVelocityEXT &velocity = hand.velocities[joint];
		const XrQuaternionf &q = location.pose.orientation;
		const XRHandTracker::HandJoint godot_joint = (XRHandTracker::HandJoint)joint;

		Transform3D local;
		BitField<XRHandTracker::HandJointFlags> flags = 0;
		if ((location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) && (q.x != 0.0f || q.y != 0.0f || q.z != 0.0f || q.w != 0.0f)) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_ORIENTATION_VALID);
			local.basis = Basis(Quaternion(q.x, q.y, q.z, q.w) * bone_adjustment);
		}
		if (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_POSITION_VALID);
			local.origin = to_vector(location.pose.position);
		}
		if (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_ORIENTATION_TRACKED);
		}
		if (location.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_POSITION_TRACKED);
		}
		Vector3 linear;
		Vector3 angular;
		if (velocity.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_LINEAR_VELOCITY_VALID);
			linear = p_to_tracker.basis.xform(to_vector(velocity.linearVelocity)) * p_inv_world_scale;
			tracker->set_hand_joint_linear_velocity(godot_joint, linear);
		}
		if (velocity.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
			flags.set_flag(XRHandTracker::HAND_JOINT_FLAG_ANGULAR_VELOCITY_VALID);
			angular = p_to_tracker.basis.xform(to_vector(velocity.angularVelocity));
			tracker->set_hand_joint_angular_velocity(godot_joint, angular);
		}

		Transform3D t = p_to_tracker * local;
		t.origin *= p_inv_world_scale;
		tracker->set_hand_joint_flags(godot_joint, flags);
		tracker->set_hand_joint_transform(godot_joint, t);
		tracker->set_hand_joint_radius(godot_joint, location.radius * p_inv_world_scale);

		if (joint == XR_HAND_JOINT_PALM_EXT) {
			if (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) {
				tracker->set_has_tracking_data(true);
				tracker->set_pose(names.pose_default, t, linear, angular, confidence_of(location.locationFlags));
			} else {
				tracker->set_has_tracking_data(false);
				tracker->invalidate_pose(names.pose_default);
			}
		}
	}
}

void DisplayXRInput::trigger_haptic_pulse(const StringName &p_tracker_name, double p_frequency, double p_amplitude, double p_duration_sec) {
	int hand = -1;
	if (p_tracker_name == names.left_hand) {
		hand = 0;
	} else if (p_tracker_name == names.right_hand) {
		hand = 1;
	}
	if (!started || hand < 0) {
		return;
	}
	// As the Unreal plugin: amplitude 0 stops the pulse.
	if (p_amplitude <= 0.0) {
		input.stop_haptic(hand);
	} else {
		input.apply_haptic(hand, (float)p_amplitude, (float)p_frequency, (float)p_duration_sec);
	}
}
