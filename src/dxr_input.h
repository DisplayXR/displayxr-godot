// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Hands and controllers on the plugin's own session, the OpenXR side. Same
// calls as the Unity and Unreal plugins:
//
//   instance  XR_EXT_hand_tracking and XR_LOGITECH_mx_ink_stylus_interaction,
//             each only when the runtime offers it
//   session   the "displayxr_input" action set, its actions and suggested
//             bindings (khr/simple_controller; the stylus profile with its
//             extension), attached to the session; action spaces; one hand
//             tracker per hand when the system has a hand tracking source
//   frame     after xrLocateViews, at the same display time: the hand joints
//             with the same rig descriptor chained (XR_DXR_view_rig spec 4),
//             so they come back in the rig frame; then xrSyncActions, the
//             action states and the action poses in the LOCAL space, which
//             the runtime returns in the frame of the latest view locate's rig
//
// The rig frame is the rig node's space (the rig pose is identity, see
// Session::build_rig_chain), in world units. Engine-neutral like
// dxr::Session; DisplayXRInput publishes the result as Godot trackers. Not
// used on Godot's OpenXR module, whose own action map and hand tracking run
// there.

#pragma once

#include "dxr_session.h"

#include <vector>

namespace dxr {

enum InputPoseKind {
	INPUT_POSE_GRIP,
	INPUT_POSE_AIM,
	INPUT_POSE_TIP, // stylus profile only
	INPUT_POSE_COUNT,
};

// The interaction profile the runtime bound to a hand.
enum InputProfile {
	INPUT_PROFILE_NONE,
	INPUT_PROFILE_SIMPLE, // /interaction_profiles/khr/simple_controller
	INPUT_PROFILE_STYLUS, // /interaction_profiles/logitech/mx_ink_stylus_logitech
	INPUT_PROFILE_OTHER,
};

// One action pose, located in the session's LOCAL space.
struct InputPose {
	bool active = false; // the action is bound and active this frame
	XrSpaceLocationFlags flags = 0;
	XrPosef pose = { { 0.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.0f } };
	XrSpaceVelocityFlags velocity_flags = 0;
	XrVector3f linear_velocity = { 0.0f, 0.0f, 0.0f };
	XrVector3f angular_velocity = { 0.0f, 0.0f, 0.0f };
};

// One hand's device (/user/hand/left or /user/hand/right) this frame.
// Unbound or inactive actions read as false / 0.
struct ControllerState {
	InputProfile profile = INPUT_PROFILE_NONE;
	bool active = false; // any action of this hand is active
	InputPose poses[INPUT_POSE_COUNT];
	bool select = false; // simple: select click; stylus: the tip, thresholded by the runtime
	bool menu = false;
	float tip_force = 0.0f; // 0..1
	float middle_force = 0.0f; // 0..1
	bool front_click = false;
	bool front_double_tap = false;
	bool back_click = false;
	bool back_double_tap = false;
	bool docked = false;
};

// One hand's joints (XR_EXT_hand_tracking). While the hand is not tracked
// the last joints are kept and active is false.
struct HandState {
	bool active = false;
	bool ever_active = false;
	XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT] = {};
	XrHandJointVelocityEXT velocities[XR_HAND_JOINT_COUNT_EXT] = {};
};

// What one update() read.
struct InputFrame {
	ControllerState controllers[2]; // left, right
	HandState hands[2]; // left, right
	// The joints came back in the rig frame (the rig was chained); otherwise
	// they are LOCAL-space metres (a runtime older than view_rig spec 4).
	bool hands_in_rig_frame = false;
};

class Input {
public:
	~Input() { stop(); }

	// Before xrCreateInstance: the optional extensions hands (p_hands) and
	// controllers (p_controllers) need, each only if the runtime offers it,
	// appended to r_names.
	void add_instance_extensions(PFN_xrGetInstanceProcAddr p_gipa, bool p_hands, bool p_controllers, std::vector<const char *> &r_names);

	// Once the session exists (its LOCAL space too): action set, bindings,
	// attach, action spaces, hand trackers. Returns true when there is
	// anything to serve.
	bool start(PFN_xrGetInstanceProcAddr p_gipa, const Session &p_session);
	// Destroys what start() made. Call before the session and the instance go.
	void stop();

	// Each frame, right after the views were located with p_rig.
	void update(const Session &p_session, const RigParams &p_rig);

	bool is_running() const { return instance != XR_NULL_HANDLE; }
	bool has_hand_trackers() const { return hand_trackers[0] != XR_NULL_HANDLE; }
	bool has_controllers() const { return attached; }
	// The stylus actions exist (the runtime offered the stylus profile).
	bool has_stylus_actions() const { return stylus_suggested; }
	const InputFrame &get_frame() const { return frame; }
	// The bound profile's path ("" when none); changes bump the generation.
	const char *get_profile_path(int p_hand) const { return profile_names[p_hand < 1 ? 0 : 1]; }
	uint32_t get_profile_generation() const { return profile_generation; }

	// The hand's /output/haptic. Amplitude 0..1; frequency 0 lets the runtime
	// choose; duration 0 is the runtime's shortest pulse.
	bool apply_haptic(int p_hand, float p_amplitude, float p_frequency, float p_duration_s);
	void stop_haptic(int p_hand);

private:
	enum Action {
		ACTION_GRIP_POSE,
		ACTION_AIM_POSE,
		ACTION_TIP_POSE,
		ACTION_SELECT,
		ACTION_MENU,
		ACTION_TIP_FORCE,
		ACTION_MIDDLE_FORCE,
		ACTION_FRONT_CLICK,
		ACTION_FRONT_DOUBLE_TAP,
		ACTION_BACK_CLICK,
		ACTION_BACK_DOUBLE_TAP,
		ACTION_DOCKED,
		ACTION_HAPTIC,
		ACTION_COUNT,
	};

	// One suggested binding, for both hands: /user/hand/<hand><component>.
	struct Binding {
		Action action;
		const char *component;
	};

	void resolve_functions(const Session &p_session);
	void start_hand_tracking(const Session &p_session, uint32_t p_view_rig_version);
	void start_controllers();
	XrPath to_path(const char *p_string) const;
	XrAction create_action(const char *p_name, const char *p_localized, XrActionType p_type);
	bool suggest_simple_controller();
	bool suggest_stylus();
	bool suggest(const char *p_profile, const Binding *p_bindings, int p_count);
	// Per session: attach, action spaces, hand trackers.
	void attach_session(const Session &p_session);
	void destroy_session_children();
	// The session changed under us: its children went with it.
	void forget_session_children();

	void locate_hands(const Session &p_session, const RigParams &p_rig, XrTime p_time);
	void sync_controllers(XrTime p_time);
	void refresh_profiles();
	bool read_bool(Action p_action, int p_hand, bool &r_active) const;
	float read_float(Action p_action, int p_hand, bool &r_active) const;

	// What add_instance_extensions() found and asked for.
	bool want_hands = false;
	bool want_controllers = false;
	bool ext_hand_tracking = false;
	bool ext_stylus = false;

	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system_id = XR_NULL_SYSTEM_ID;
	XrSession session = XR_NULL_HANDLE;
	XrSpace base_space = XR_NULL_HANDLE; // the session's LOCAL space (the views' space)

	bool hands_supported = false; // XrSystemHandTrackingPropertiesEXT
	bool hands_rig_chained = false; // view_rig spec 4: the rig goes on the joint locate
	XrHandTrackerEXT hand_trackers[2] = { XR_NULL_HANDLE, XR_NULL_HANDLE };
	int hand_locate_failures = 0;

	XrActionSet action_set = XR_NULL_HANDLE;
	XrAction actions[ACTION_COUNT] = {};
	XrPath hand_paths[2] = { XR_NULL_PATH, XR_NULL_PATH };
	XrPath simple_profile = XR_NULL_PATH;
	XrPath stylus_profile = XR_NULL_PATH;
	bool simple_suggested = false;
	bool stylus_suggested = false;
	bool attached = false;
	XrSpace action_spaces[2][INPUT_POSE_COUNT] = {};
	bool sync_failure_logged = false;
	uint32_t profile_poll = 0;
	XrPath profile_paths[2] = { XR_NULL_PATH, XR_NULL_PATH };
	char profile_names[2][XR_MAX_PATH_LENGTH] = {};
	uint32_t profile_generation = 0;

	InputFrame frame;

	PFN_xrStringToPath xrStringToPath_ = nullptr;
	PFN_xrPathToString xrPathToString_ = nullptr;
	PFN_xrCreateActionSet xrCreateActionSet_ = nullptr;
	PFN_xrDestroyActionSet xrDestroyActionSet_ = nullptr;
	PFN_xrCreateAction xrCreateAction_ = nullptr;
	PFN_xrSuggestInteractionProfileBindings xrSuggestInteractionProfileBindings_ = nullptr;
	PFN_xrAttachSessionActionSets xrAttachSessionActionSets_ = nullptr;
	PFN_xrCreateActionSpace xrCreateActionSpace_ = nullptr;
	PFN_xrDestroySpace xrDestroySpace_ = nullptr;
	PFN_xrSyncActions xrSyncActions_ = nullptr;
	PFN_xrGetActionStateBoolean xrGetActionStateBoolean_ = nullptr;
	PFN_xrGetActionStateFloat xrGetActionStateFloat_ = nullptr;
	PFN_xrGetActionStatePose xrGetActionStatePose_ = nullptr;
	PFN_xrLocateSpace xrLocateSpace_ = nullptr;
	PFN_xrGetCurrentInteractionProfile xrGetCurrentInteractionProfile_ = nullptr;
	PFN_xrApplyHapticFeedback xrApplyHapticFeedback_ = nullptr;
	PFN_xrStopHapticFeedback xrStopHapticFeedback_ = nullptr;
	PFN_xrCreateHandTrackerEXT xrCreateHandTrackerEXT_ = nullptr;
	PFN_xrDestroyHandTrackerEXT xrDestroyHandTrackerEXT_ = nullptr;
	PFN_xrLocateHandJointsEXT xrLocateHandJointsEXT_ = nullptr;
};

} // namespace dxr
