// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_input.h"

#include <cstdio>
#include <cstring>

using namespace godot;

namespace dxr {

namespace {

const char *const SIMPLE_PROFILE = "/interaction_profiles/khr/simple_controller";
const char *const STYLUS_PROFILE = "/interaction_profiles/logitech/mx_ink_stylus_logitech";
const char *const HAND_PATHS[2] = { "/user/hand/left", "/user/hand/right" };
const char *const HAND_NAMES[2] = { "left", "right" };

// XR_DXR_view_rig spec 4: the rig descriptor is also valid on
// XrHandJointsLocateInfoEXT, and the joints come back in the rig frame. An
// older runtime ignores it without an error, so the version is the gate.
constexpr uint32_t VIEW_RIG_HAND_JOINTS_SPEC = 4;
// Spec 5: under a camera rig the glass lands on the convergence plane (spec 4
// placed it at the nominal viewer distance, metric).
constexpr uint32_t VIEW_RIG_CAMERA_HAND_JOINTS_SPEC = 5;

// The bound interaction profile is read again this often (synced frames),
// and right after the attach. A hot plug changes it.
constexpr uint32_t PROFILE_POLL_FRAMES = 15;

// Bindings of one call; the largest is the stylus at 12 per hand.
constexpr int MAX_SUGGESTED_BINDINGS = 32;

} // namespace

void Input::add_instance_extensions(PFN_xrGetInstanceProcAddr p_gipa, bool p_hands, bool p_controllers, std::vector<const char *> &r_names) {
	want_hands = p_hands;
	want_controllers = p_controllers;
	// An extension the runtime does not offer would fail xrCreateInstance.
	ext_hand_tracking = p_hands && Session::extension_version(p_gipa, XR_EXT_HAND_TRACKING_EXTENSION_NAME) != 0;
	ext_stylus = p_controllers && Session::extension_version(p_gipa, XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME) != 0;
	if (ext_hand_tracking) {
		r_names.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
	} else if (p_hands) {
		log_info("the runtime does not offer ", XR_EXT_HAND_TRACKING_EXTENSION_NAME, ": no hand tracking.");
	}
	if (ext_stylus) {
		// Only makes the stylus profile's paths legal for the bindings.
		r_names.push_back(XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME);
	} else if (p_controllers) {
		log_info("the runtime does not offer ", XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME,
				": controllers through khr/simple_controller only.");
	}
}

void Input::resolve_functions(const Session &p_session) {
#define DXR_INPUT_RESOLVE(name) name##_ = reinterpret_cast<PFN_##name>(p_session.get_function(#name))
	DXR_INPUT_RESOLVE(xrStringToPath);
	DXR_INPUT_RESOLVE(xrPathToString);
	DXR_INPUT_RESOLVE(xrCreateActionSet);
	DXR_INPUT_RESOLVE(xrDestroyActionSet);
	DXR_INPUT_RESOLVE(xrCreateAction);
	DXR_INPUT_RESOLVE(xrSuggestInteractionProfileBindings);
	DXR_INPUT_RESOLVE(xrAttachSessionActionSets);
	DXR_INPUT_RESOLVE(xrCreateActionSpace);
	DXR_INPUT_RESOLVE(xrDestroySpace);
	DXR_INPUT_RESOLVE(xrSyncActions);
	DXR_INPUT_RESOLVE(xrGetActionStateBoolean);
	DXR_INPUT_RESOLVE(xrGetActionStateFloat);
	DXR_INPUT_RESOLVE(xrGetActionStatePose);
	DXR_INPUT_RESOLVE(xrLocateSpace);
	DXR_INPUT_RESOLVE(xrGetCurrentInteractionProfile);
	DXR_INPUT_RESOLVE(xrApplyHapticFeedback);
	DXR_INPUT_RESOLVE(xrStopHapticFeedback);
	if (ext_hand_tracking) {
		DXR_INPUT_RESOLVE(xrCreateHandTrackerEXT);
		DXR_INPUT_RESOLVE(xrDestroyHandTrackerEXT);
		DXR_INPUT_RESOLVE(xrLocateHandJointsEXT);
	}
#undef DXR_INPUT_RESOLVE
}

bool Input::start(PFN_xrGetInstanceProcAddr p_gipa, const Session &p_session) {
	stop();
	if ((!want_hands && !want_controllers) || p_session.get_session() == XR_NULL_HANDLE || p_session.get_space() == XR_NULL_HANDLE) {
		return false;
	}
	instance = p_session.get_instance();
	system_id = p_session.get_system_id();
	resolve_functions(p_session);
	if (ext_hand_tracking) {
		start_hand_tracking(p_session, Session::extension_version(p_gipa, XR_DXR_VIEW_RIG_EXTENSION_NAME));
	}
	if (want_controllers) {
		start_controllers();
	}
	attach_session(p_session);
	if (!has_hand_trackers() && !has_controllers()) {
		stop();
		return false;
	}
	return true;
}

void Input::start_hand_tracking(const Session &p_session, uint32_t p_view_rig_version) {
	if (!xrCreateHandTrackerEXT_ || !xrDestroyHandTrackerEXT_ || !xrLocateHandJointsEXT_) {
		log_warn(XR_EXT_HAND_TRACKING_EXTENSION_NAME, " is enabled but its functions did not resolve: no hand tracking.");
		return;
	}
	// The runtime always offers the extension; it reports support only while
	// an input provider with hand tracking is registered and present.
	auto get_properties = reinterpret_cast<PFN_xrGetSystemProperties>(p_session.get_function("xrGetSystemProperties"));
	XrSystemHandTrackingPropertiesEXT hand_properties = { XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT };
	XrSystemProperties properties = { XR_TYPE_SYSTEM_PROPERTIES };
	properties.next = &hand_properties;
	hands_supported = get_properties && XR_SUCCEEDED(get_properties(instance, system_id, &properties)) &&
			hand_properties.supportsHandTracking == XR_TRUE;
	if (!hands_supported) {
		log_info("hand tracking: the system reports no hand tracking source (no hand tracking input provider registered or present).");
		return;
	}
	hands_rig_chained = p_view_rig_version >= VIEW_RIG_HAND_JOINTS_SPEC;
	if (!hands_rig_chained) {
		log_warn("hand tracking: ", XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ", (int64_t)p_view_rig_version, " cannot place the joints in the rig frame (spec ",
				(int64_t)VIEW_RIG_HAND_JOINTS_SPEC, " or later), so they come in LOCAL metres, relative to the XROrigin3D as on Godot's OpenXR module. Update DisplayXR.");
	} else if (p_view_rig_version < VIEW_RIG_CAMERA_HAND_JOINTS_SPEC) {
		log_info("hand tracking: joints in the rig frame (", XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ",
				(int64_t)p_view_rig_version, "); under a DisplayXRCamera they need spec ", (int64_t)VIEW_RIG_CAMERA_HAND_JOINTS_SPEC,
				" to sit on the convergence plane. Update DisplayXR for camera rigs.");
	} else {
		log_info("hand tracking: joints in the rig frame (", XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ", (int64_t)p_view_rig_version, ").");
	}
}

XrPath Input::to_path(const char *p_string) const {
	XrPath path = XR_NULL_PATH;
	if (!xrStringToPath_ || XR_FAILED(xrStringToPath_(instance, p_string, &path))) {
		return XR_NULL_PATH;
	}
	return path;
}

XrAction Input::create_action(const char *p_name, const char *p_localized, XrActionType p_type) {
	XrActionCreateInfo info = { XR_TYPE_ACTION_CREATE_INFO };
	std::strncpy(info.actionName, p_name, XR_MAX_ACTION_NAME_SIZE - 1);
	std::strncpy(info.localizedActionName, p_localized, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
	info.actionType = p_type;
	info.countSubactionPaths = 2;
	info.subactionPaths = hand_paths;
	XrAction action = XR_NULL_HANDLE;
	const XrResult result = xrCreateAction_(action_set, &info, &action);
	if (XR_FAILED(result)) {
		log_warn("xrCreateAction(", p_name, ") failed: ", xr_str(result));
		return XR_NULL_HANDLE;
	}
	return action;
}

void Input::start_controllers() {
	if (!xrStringToPath_ || !xrCreateActionSet_ || !xrDestroyActionSet_ || !xrCreateAction_ || !xrSuggestInteractionProfileBindings_ ||
			!xrAttachSessionActionSets_ || !xrCreateActionSpace_ || !xrDestroySpace_ || !xrSyncActions_ || !xrGetActionStateBoolean_ ||
			!xrGetActionStateFloat_ || !xrGetActionStatePose_ || !xrLocateSpace_) {
		log_warn("the runtime lacks the OpenXR action functions: no controllers.");
		return;
	}
	hand_paths[0] = to_path(HAND_PATHS[0]);
	hand_paths[1] = to_path(HAND_PATHS[1]);
	simple_profile = to_path(SIMPLE_PROFILE);
	stylus_profile = ext_stylus ? to_path(STYLUS_PROFILE) : XR_NULL_PATH;

	XrActionSetCreateInfo info = { XR_TYPE_ACTION_SET_CREATE_INFO };
	std::strncpy(info.actionSetName, "displayxr_input", XR_MAX_ACTION_SET_NAME_SIZE - 1);
	std::strncpy(info.localizedActionSetName, "DisplayXR Input", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
	const XrResult result = xrCreateActionSet_(instance, &info, &action_set);
	if (XR_FAILED(result)) {
		log_warn("xrCreateActionSet failed: ", xr_str(result), "; no controllers.");
		action_set = XR_NULL_HANDLE;
		return;
	}

	actions[ACTION_GRIP_POSE] = create_action("grip_pose", "Grip Pose", XR_ACTION_TYPE_POSE_INPUT);
	actions[ACTION_AIM_POSE] = create_action("aim_pose", "Aim Pose", XR_ACTION_TYPE_POSE_INPUT);
	actions[ACTION_SELECT] = create_action("select", "Select", XR_ACTION_TYPE_BOOLEAN_INPUT);
	actions[ACTION_MENU] = create_action("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT);
	actions[ACTION_HAPTIC] = create_action("haptic", "Haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT);
	if (stylus_profile != XR_NULL_PATH) {
		actions[ACTION_TIP_POSE] = create_action("tip_pose", "Tip Pose", XR_ACTION_TYPE_POSE_INPUT);
		actions[ACTION_TIP_FORCE] = create_action("tip_force", "Tip Force", XR_ACTION_TYPE_FLOAT_INPUT);
		actions[ACTION_MIDDLE_FORCE] = create_action("middle_force", "Middle Force", XR_ACTION_TYPE_FLOAT_INPUT);
		actions[ACTION_FRONT_CLICK] = create_action("front_click", "Front Button", XR_ACTION_TYPE_BOOLEAN_INPUT);
		actions[ACTION_FRONT_DOUBLE_TAP] = create_action("front_double_tap", "Front Button Double Tap", XR_ACTION_TYPE_BOOLEAN_INPUT);
		actions[ACTION_BACK_CLICK] = create_action("back_click", "Back Button", XR_ACTION_TYPE_BOOLEAN_INPUT);
		actions[ACTION_BACK_DOUBLE_TAP] = create_action("back_double_tap", "Back Button Double Tap", XR_ACTION_TYPE_BOOLEAN_INPUT);
		actions[ACTION_DOCKED] = create_action("docked", "Docked", XR_ACTION_TYPE_BOOLEAN_INPUT);
	}

	simple_suggested = suggest_simple_controller();
	stylus_suggested = stylus_profile != XR_NULL_PATH && suggest_stylus();
	log_info("controllers: bindings suggested: khr/simple_controller ", simple_suggested ? "yes" : "REFUSED",
			", logitech/mx_ink_stylus_logitech ", stylus_profile == XR_NULL_PATH ? "no (not offered)" : (stylus_suggested ? "yes" : "REFUSED"), ".");
}

bool Input::suggest(const char *p_profile, const Binding *p_bindings, int p_count) {
	XrActionSuggestedBinding bindings[MAX_SUGGESTED_BINDINGS];
	uint32_t count = 0;
	char path[XR_MAX_PATH_LENGTH];
	for (int h = 0; h < 2; h++) {
		for (int i = 0; i < p_count && count < MAX_SUGGESTED_BINDINGS; i++) {
			const XrAction action = actions[p_bindings[i].action];
			if (action == XR_NULL_HANDLE) {
				continue;
			}
			std::snprintf(path, sizeof(path), "%s%s", HAND_PATHS[h], p_bindings[i].component);
			const XrPath binding = to_path(path);
			if (binding != XR_NULL_PATH) {
				bindings[count++] = { action, binding };
			}
		}
	}
	XrInteractionProfileSuggestedBinding suggested = { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
	suggested.interactionProfile = to_path(p_profile);
	suggested.countSuggestedBindings = count;
	suggested.suggestedBindings = bindings;
	const XrResult result = xrSuggestInteractionProfileBindings_(instance, &suggested);
	if (XR_FAILED(result)) {
		log_info("xrSuggestInteractionProfileBindings(", p_profile, ", ", (int64_t)count, " bindings) failed: ", xr_str(result));
		return false;
	}
	return true;
}

bool Input::suggest_simple_controller() {
	static const Binding bindings[] = {
		{ ACTION_GRIP_POSE, "/input/grip/pose" },
		{ ACTION_AIM_POSE, "/input/aim/pose" },
		{ ACTION_SELECT, "/input/select/click" },
		{ ACTION_MENU, "/input/menu/click" },
		{ ACTION_HAPTIC, "/output/haptic" },
	};
	return suggest(SIMPLE_PROFILE, bindings, (int)(sizeof(bindings) / sizeof(bindings[0])));
}

bool Input::suggest_stylus() {
	// One unsupported path fails the whole call, so a runtime that serves the
	// profile without some optional part is asked again with less (as in the
	// Unreal plugin) rather than losing the stylus. /input/system/click is not
	// bound: the runtime may keep it.
	static const Binding bindings[] = {
		// Fewest: poses, the tip, haptics. Select on the tip too (the runtime
		// thresholds the force), so "select" works with either device.
		{ ACTION_GRIP_POSE, "/input/grip/pose" },
		{ ACTION_AIM_POSE, "/input/aim/pose" },
		{ ACTION_TIP_POSE, "/input/tip_logitech/pose" },
		{ ACTION_TIP_FORCE, "/input/tip_logitech/force" },
		{ ACTION_SELECT, "/input/tip_logitech/force" },
		{ ACTION_HAPTIC, "/output/haptic" },
		// Then the middle force and the cluster buttons.
		{ ACTION_MIDDLE_FORCE, "/input/cluster_middle_logitech/force" },
		{ ACTION_FRONT_CLICK, "/input/cluster_front_logitech/click" },
		{ ACTION_BACK_CLICK, "/input/cluster_back_logitech/click" },
		// Then the double taps and the dock.
		{ ACTION_FRONT_DOUBLE_TAP, "/input/cluster_front_logitech/double_tap_logitech" },
		{ ACTION_BACK_DOUBLE_TAP, "/input/cluster_back_logitech/double_tap_logitech" },
		{ ACTION_DOCKED, "/input/dock_logitech/docked_logitech" },
	};
	static const int tier_counts[] = { 12, 9, 6 };
	for (int tier = 0; tier < 3; tier++) {
		if (suggest(STYLUS_PROFILE, bindings, tier_counts[tier])) {
			if (tier > 0) {
				log_warn("the runtime took the stylus bindings only without ",
						tier == 1 ? "the double taps and the dock." : "the middle force, the buttons, the double taps and the dock.");
			}
			return true;
		}
	}
	return false;
}

void Input::attach_session(const Session &p_session) {
	session = p_session.get_session();
	base_space = p_session.get_space();

	if (hands_supported) {
		for (int h = 0; h < 2; h++) {
			XrHandTrackerCreateInfoEXT info = { XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT };
			info.hand = h == 0 ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
			info.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
			const XrResult result = xrCreateHandTrackerEXT_(session, &info, &hand_trackers[h]);
			if (XR_FAILED(result)) {
				log_warn("xrCreateHandTrackerEXT(", HAND_NAMES[h], ") failed: ", xr_str(result), "; no hand tracking.");
				hand_trackers[h] = XR_NULL_HANDLE;
				for (XrHandTrackerEXT &tracker : hand_trackers) {
					if (tracker != XR_NULL_HANDLE) {
						xrDestroyHandTrackerEXT_(tracker);
					}
					tracker = XR_NULL_HANDLE;
				}
				break;
			}
		}
		if (has_hand_trackers()) {
			log_info("hand tracking: trackers created (left and right, ", (int64_t)XR_HAND_JOINT_COUNT_EXT, " joints each).");
		}
	}

	if (action_set != XR_NULL_HANDLE && (simple_suggested || stylus_suggested)) {
		XrSessionActionSetsAttachInfo info = { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
		info.countActionSets = 1;
		info.actionSets = &action_set;
		const XrResult result = xrAttachSessionActionSets_(session, &info);
		if (XR_FAILED(result)) {
			log_warn("xrAttachSessionActionSets failed: ", xr_str(result), "; no controllers.");
		} else {
			attached = true;
			// Action spaces after the attach: their actions must be attached.
			static const Action pose_actions[INPUT_POSE_COUNT] = { ACTION_GRIP_POSE, ACTION_AIM_POSE, ACTION_TIP_POSE };
			for (int h = 0; h < 2; h++) {
				for (int p = 0; p < INPUT_POSE_COUNT; p++) {
					action_spaces[h][p] = XR_NULL_HANDLE;
					if (actions[pose_actions[p]] == XR_NULL_HANDLE) {
						continue;
					}
					XrActionSpaceCreateInfo space_info = { XR_TYPE_ACTION_SPACE_CREATE_INFO };
					space_info.action = actions[pose_actions[p]];
					space_info.subactionPath = hand_paths[h];
					space_info.poseInActionSpace.orientation.w = 1.0f;
					const XrResult space_result = xrCreateActionSpace_(session, &space_info, &action_spaces[h][p]);
					if (XR_FAILED(space_result)) {
						log_warn("xrCreateActionSpace(", HAND_NAMES[h], " pose ", (int64_t)p, ") failed: ", xr_str(space_result));
						action_spaces[h][p] = XR_NULL_HANDLE;
					}
				}
			}
			log_info("controllers: action set attached.");
		}
	}

	frame = InputFrame();
	frame.hands_in_rig_frame = hands_rig_chained;
	hand_locate_failures = 0;
	sync_failure_logged = false;
	profile_poll = 0;
	for (int h = 0; h < 2; h++) {
		profile_paths[h] = XR_NULL_PATH;
		profile_names[h][0] = '\0';
	}
	profile_generation++;
}

void Input::destroy_session_children() {
	for (XrHandTrackerEXT &tracker : hand_trackers) {
		if (tracker != XR_NULL_HANDLE && xrDestroyHandTrackerEXT_) {
			xrDestroyHandTrackerEXT_(tracker);
		}
	}
	for (auto &spaces : action_spaces) {
		for (XrSpace &space : spaces) {
			if (space != XR_NULL_HANDLE && xrDestroySpace_) {
				xrDestroySpace_(space);
			}
		}
	}
	forget_session_children();
}

void Input::forget_session_children() {
	for (XrHandTrackerEXT &tracker : hand_trackers) {
		tracker = XR_NULL_HANDLE;
	}
	for (auto &spaces : action_spaces) {
		for (XrSpace &space : spaces) {
			space = XR_NULL_HANDLE;
		}
	}
	attached = false;
	session = XR_NULL_HANDLE;
	base_space = XR_NULL_HANDLE;
}

void Input::stop() {
	if (instance == XR_NULL_HANDLE) {
		return;
	}
	// Children first: trackers and action spaces belong to the session, the
	// action set (and its actions) to the instance.
	destroy_session_children();
	if (action_set != XR_NULL_HANDLE && xrDestroyActionSet_) {
		xrDestroyActionSet_(action_set);
	}
	action_set = XR_NULL_HANDLE;
	for (XrAction &action : actions) {
		action = XR_NULL_HANDLE;
	}
	instance = XR_NULL_HANDLE;
	system_id = XR_NULL_SYSTEM_ID;
	hands_supported = false;
	hands_rig_chained = false;
	simple_suggested = false;
	stylus_suggested = false;
	simple_profile = XR_NULL_PATH;
	stylus_profile = XR_NULL_PATH;
	hand_paths[0] = XR_NULL_PATH;
	hand_paths[1] = XR_NULL_PATH;
	frame = InputFrame();
	for (int h = 0; h < 2; h++) {
		profile_paths[h] = XR_NULL_PATH;
		profile_names[h][0] = '\0';
	}
	profile_generation++;
}

void Input::update(const Session &p_session, const RigParams &p_rig) {
	if (instance == XR_NULL_HANDLE) {
		return;
	}
	if (p_session.get_instance() != instance) {
		// Made again without us: our handles went with the old instance.
		log_warn("the OpenXR instance changed; hands and controllers stay off until DisplayXR starts again.");
		forget_session_children();
		action_set = XR_NULL_HANDLE;
		for (XrAction &action : actions) {
			action = XR_NULL_HANDLE;
		}
		instance = XR_NULL_HANDLE;
		frame = InputFrame();
		return;
	}
	if (p_session.get_session() != session) {
		// A new session on the same instance: the old one's trackers and
		// spaces went with it; the action set attaches to the new one.
		forget_session_children();
		if (p_session.get_session() == XR_NULL_HANDLE) {
			return;
		}
		attach_session(p_session);
	}
	const XrTime time = p_session.get_predicted_display_time();
	if (time == 0 || base_space == XR_NULL_HANDLE) {
		return; // no frame yet: a locate at 0 is XR_ERROR_TIME_INVALID
	}
	locate_hands(p_session, p_rig, time);
	sync_controllers(time);
}

void Input::locate_hands(const Session &p_session, const RigParams &p_rig, XrTime p_time) {
	if (!has_hand_trackers()) {
		return;
	}
	// The same descriptor the views were just located with: the runtime then
	// maps the joints exactly as it mapped the views (canvas centre and scale
	// included), with the rig pose taken in the base space.
	RigChain chain;
	const void *rig_next = hands_rig_chained ? p_session.build_rig_chain(p_rig, chain) : nullptr;

	for (int h = 0; h < 2; h++) {
		HandState &hand = frame.hands[h];
		XrHandJointsLocateInfoEXT info = { XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT };
		info.next = rig_next;
		info.baseSpace = base_space;
		info.time = p_time;

		// Located aside, so a hand that is not tracked keeps its last joints.
		XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
		XrHandJointVelocityEXT velocities[XR_HAND_JOINT_COUNT_EXT];
		XrHandJointVelocitiesEXT velocity_info = { XR_TYPE_HAND_JOINT_VELOCITIES_EXT };
		velocity_info.jointCount = XR_HAND_JOINT_COUNT_EXT;
		velocity_info.jointVelocities = velocities;
		XrHandJointLocationsEXT locations = { XR_TYPE_HAND_JOINT_LOCATIONS_EXT };
		locations.next = &velocity_info;
		locations.jointCount = XR_HAND_JOINT_COUNT_EXT;
		locations.jointLocations = joints;

		const XrResult result = xrLocateHandJointsEXT_(hand_trackers[h], &info, &locations);
		if (XR_FAILED(result)) {
			if (hand_locate_failures++ < 3) {
				log_warn("xrLocateHandJointsEXT(", HAND_NAMES[h], ") failed: ", xr_str(result));
			}
			hand.active = false;
			continue;
		}
		const bool active = locations.isActive == XR_TRUE;
		if (active) {
			std::memcpy(hand.joints, joints, sizeof(joints));
			std::memcpy(hand.velocities, velocities, sizeof(velocities));
			hand.ever_active = true;
		}
		if (active != hand.active) {
			if (active) {
				const XrVector3f &wrist = joints[XR_HAND_JOINT_WRIST_EXT].pose.position;
				log_info(HAND_NAMES[h], " hand tracked: wrist at (", wrist.x, ", ", wrist.y, ", ", wrist.z, ")",
						hands_rig_chained ? " in the rig frame" : " in LOCAL metres");
			} else {
				log_info(HAND_NAMES[h], " hand lost; its last joints are kept.");
			}
		}
		hand.active = active;
	}
}

bool Input::read_bool(Action p_action, int p_hand, bool &r_active) const {
	if (actions[p_action] == XR_NULL_HANDLE) {
		return false;
	}
	XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
	info.action = actions[p_action];
	info.subactionPath = hand_paths[p_hand];
	XrActionStateBoolean state = { XR_TYPE_ACTION_STATE_BOOLEAN };
	if (XR_FAILED(xrGetActionStateBoolean_(session, &info, &state)) || state.isActive != XR_TRUE) {
		return false;
	}
	r_active = true;
	return state.currentState == XR_TRUE;
}

float Input::read_float(Action p_action, int p_hand, bool &r_active) const {
	if (actions[p_action] == XR_NULL_HANDLE) {
		return 0.0f;
	}
	XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
	info.action = actions[p_action];
	info.subactionPath = hand_paths[p_hand];
	XrActionStateFloat state = { XR_TYPE_ACTION_STATE_FLOAT };
	if (XR_FAILED(xrGetActionStateFloat_(session, &info, &state)) || state.isActive != XR_TRUE) {
		return 0.0f;
	}
	r_active = true;
	return state.currentState < 0.0f ? 0.0f : (state.currentState > 1.0f ? 1.0f : state.currentState);
}

void Input::refresh_profiles() {
	if (!xrGetCurrentInteractionProfile_) {
		return;
	}
	for (int h = 0; h < 2; h++) {
		XrInteractionProfileState state = { XR_TYPE_INTERACTION_PROFILE_STATE };
		XrPath profile = XR_NULL_PATH;
		if (XR_SUCCEEDED(xrGetCurrentInteractionProfile_(session, hand_paths[h], &state))) {
			profile = state.interactionProfile;
		}
		if (profile == profile_paths[h]) {
			continue;
		}
		profile_paths[h] = profile;
		profile_names[h][0] = '\0';
		uint32_t length = 0;
		if (profile != XR_NULL_PATH && xrPathToString_) {
			xrPathToString_(instance, profile, XR_MAX_PATH_LENGTH, &length, profile_names[h]);
		}
		InputProfile &kind = frame.controllers[h].profile;
		if (profile == XR_NULL_PATH) {
			kind = INPUT_PROFILE_NONE;
		} else if (profile == simple_profile) {
			kind = INPUT_PROFILE_SIMPLE;
		} else if (profile == stylus_profile) {
			kind = INPUT_PROFILE_STYLUS;
		} else {
			kind = INPUT_PROFILE_OTHER;
		}
		profile_generation++;
		if (profile == XR_NULL_PATH) {
			log_info(HAND_NAMES[h], " hand: no device bound.");
		} else {
			log_info(HAND_NAMES[h], " hand: ", profile_names[h], " bound.");
		}
	}
}

void Input::sync_controllers(XrTime p_time) {
	if (!attached) {
		return;
	}
	XrActiveActionSet active_set = { action_set, XR_NULL_PATH };
	XrActionsSyncInfo sync = { XR_TYPE_ACTIONS_SYNC_INFO };
	sync.countActiveActionSets = 1;
	sync.activeActionSets = &active_set;
	// XR_SESSION_NOT_FOCUSED is a success code: every action reads inactive.
	const XrResult result = xrSyncActions_(session, &sync);
	if (XR_FAILED(result)) {
		if (!sync_failure_logged) {
			sync_failure_logged = true;
			log_warn("xrSyncActions failed: ", xr_str(result), " (logged once).");
		}
		return;
	}
	if (profile_poll == 0) {
		refresh_profiles();
		profile_poll = PROFILE_POLL_FRAMES;
	}
	profile_poll--;

	for (int h = 0; h < 2; h++) {
		ControllerState &c = frame.controllers[h];
		bool any = false;
		c.select = read_bool(ACTION_SELECT, h, any);
		c.menu = read_bool(ACTION_MENU, h, any);
		c.tip_force = read_float(ACTION_TIP_FORCE, h, any);
		c.middle_force = read_float(ACTION_MIDDLE_FORCE, h, any);
		c.front_click = read_bool(ACTION_FRONT_CLICK, h, any);
		c.front_double_tap = read_bool(ACTION_FRONT_DOUBLE_TAP, h, any);
		c.back_click = read_bool(ACTION_BACK_CLICK, h, any);
		c.back_double_tap = read_bool(ACTION_BACK_DOUBLE_TAP, h, any);
		c.docked = read_bool(ACTION_DOCKED, h, any);

		static const Action pose_actions[INPUT_POSE_COUNT] = { ACTION_GRIP_POSE, ACTION_AIM_POSE, ACTION_TIP_POSE };
		for (int p = 0; p < INPUT_POSE_COUNT; p++) {
			InputPose &pose = c.poses[p];
			pose = InputPose();
			if (action_spaces[h][p] == XR_NULL_HANDLE) {
				continue;
			}
			XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
			info.action = actions[pose_actions[p]];
			info.subactionPath = hand_paths[h];
			XrActionStatePose state = { XR_TYPE_ACTION_STATE_POSE };
			if (XR_FAILED(xrGetActionStatePose_(session, &info, &state)) || state.isActive != XR_TRUE) {
				continue;
			}
			pose.active = true;
			any = true;
			// In LOCAL: the runtime returns it in the frame of the rig the
			// latest view locate chained, so it needs no rig math here.
			XrSpaceVelocity velocity = { XR_TYPE_SPACE_VELOCITY };
			XrSpaceLocation location = { XR_TYPE_SPACE_LOCATION };
			location.next = &velocity;
			if (XR_SUCCEEDED(xrLocateSpace_(action_spaces[h][p], base_space, p_time, &location))) {
				pose.flags = location.locationFlags;
				pose.pose = location.pose;
				pose.velocity_flags = velocity.velocityFlags;
				pose.linear_velocity = velocity.linearVelocity;
				pose.angular_velocity = velocity.angularVelocity;
			}
		}
		if (any != c.active) {
			const XrVector3f &at = c.poses[INPUT_POSE_AIM].pose.position;
			if (any) {
				log_info(HAND_NAMES[h], " controller active: aim at (", at.x, ", ", at.y, ", ", at.z, ") in the rig frame");
			} else {
				log_info(HAND_NAMES[h], " controller inactive.");
			}
		}
		c.active = any;
	}
}

bool Input::apply_haptic(int p_hand, float p_amplitude, float p_frequency, float p_duration_s) {
	if (!attached || p_hand < 0 || p_hand > 1 || actions[ACTION_HAPTIC] == XR_NULL_HANDLE || !xrApplyHapticFeedback_) {
		return false;
	}
	XrHapticActionInfo info = { XR_TYPE_HAPTIC_ACTION_INFO };
	info.action = actions[ACTION_HAPTIC];
	info.subactionPath = hand_paths[p_hand];
	XrHapticVibration vibration = { XR_TYPE_HAPTIC_VIBRATION };
	vibration.amplitude = p_amplitude < 0.0f ? 0.0f : (p_amplitude > 1.0f ? 1.0f : p_amplitude);
	vibration.frequency = p_frequency > 0.0f ? p_frequency : XR_FREQUENCY_UNSPECIFIED;
	vibration.duration = p_duration_s > 0.0f ? (XrDuration)((double)p_duration_s * 1.0e9 + 0.5) : XR_MIN_HAPTIC_DURATION;
	return XR_SUCCEEDED(xrApplyHapticFeedback_(session, &info, reinterpret_cast<const XrHapticBaseHeader *>(&vibration)));
}

void Input::stop_haptic(int p_hand) {
	if (!attached || p_hand < 0 || p_hand > 1 || actions[ACTION_HAPTIC] == XR_NULL_HANDLE || !xrStopHapticFeedback_) {
		return;
	}
	XrHapticActionInfo info = { XR_TYPE_HAPTIC_ACTION_INFO };
	info.action = actions[ACTION_HAPTIC];
	info.subactionPath = hand_paths[p_hand];
	xrStopHapticFeedback_(session, &info);
}

} // namespace dxr
