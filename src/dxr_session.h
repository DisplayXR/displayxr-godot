// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// OpenXR instance + session against the DisplayXR runtime.
//
// Engine-neutral on purpose: no Godot rendering types here, so the same class
// can carry a Vulkan or Linux path later. The Godot side (DisplayXRInterface)
// decides when each call happens in Godot's frame.

#pragma once

#include "dxr_common.h"
#include "dxr_runtime.h"

#include <godot_cpp/variant/string.hpp>

#include <vector>

namespace dxr {

// Used until the runtime knows the display: a 15.6" 16:9 panel seen from 60 cm.
constexpr float DEFAULT_DISPLAY_HEIGHT_M = 0.194f;
constexpr float DEFAULT_VIEWER_DISTANCE_M = 0.6f;

// What the runtime says about the physical display (XR_DXR_display_info).
struct DisplayInfo {
	bool valid = false;
	float width_m = 0.0f;
	float height_m = 0.0f;
	uint32_t pixel_width = 0;
	uint32_t pixel_height = 0;
	XrVector3f nominal_viewer = { 0.0f, 0.0f, DEFAULT_VIEWER_DISTANCE_M };
	float recommended_scale_x = 0.5f;
	float recommended_scale_y = 0.5f;

	// Where the panel sits on the desktop, in physical virtual-desktop pixels,
	// if the runtime says. Width and height are 0 when only the origin is known
	// (display_info spec 16-17).
	bool has_desktop_origin = false;
	int32_t desktop_left = 0;
	int32_t desktop_top = 0;
	int32_t desktop_width = 0;
	int32_t desktop_height = 0;
};

// One of the runtime's rendering modes (2D, 3D, ...).
struct RenderingMode {
	uint32_t index = 0;
	godot::String name;
	uint32_t view_count = 1;
	float scale_x = 1.0f;
	float scale_y = 1.0f;
	uint32_t tile_columns = 1;
	uint32_t tile_rows = 1;
	uint32_t view_width = 0;
	uint32_t view_height = 0;
	bool hardware_3d = false;
	bool active = false;
	bool requestable = true;
};

// The rig descriptor chained on xrLocateViews (XR_DXR_view_rig).
struct RigParams {
	bool camera_centric = true;
	// Camera rig.
	float ipd_factor = 1.0f;
	float parallax_factor = 1.0f;
	float convergence_diopters = 1.0f; // 1 / convergence distance (world units)
	float vertical_fov = 1.0471976f; // radians
	bool scale_depth_with_convergence = false;
	// Display rig.
	float virtual_display_height = 0.0f; // 0 = physical display height
	float perspective_factor = 1.0f;
};

// A located view: pose relative to the rig, off-axis fov.
struct LocatedView {
	XrPosef pose = { { 0, 0, 0, 1 }, { 0, 0, 0 } };
	XrFovf fov = { -0.5f, 0.5f, 0.3f, -0.3f };
};

// Events the interface acts on or turns into Godot signals.
struct SessionEvent {
	enum Type {
		SESSION_STARTED, // the session runs (xrBeginSession succeeded)
		MODE_CHANGED, // value = is 3D
		MODE_REQUEST_DENIED, // value = requested 3D (-1 none), reason = runtime reason
		HARDWARE_STATE_CHANGED, // value = hardware 3D
		SESSION_STOPPED,
		SESSION_LOST,
		EXIT_REQUESTED,
	};
	Type type;
	int32_t value = 0;
	int32_t reason = 0;
};

class Session {
public:
	~Session() { shutdown(); }

	// Instance, system and display info. No graphics yet.
	bool init_instance(const Runtime &p_runtime, const godot::String &p_app_name);

#ifdef _WIN32
	// Adapter the runtime wants the D3D12 device on (LUID packed, see dxr_d3d12.h).
	bool get_d3d12_requirements(uint64_t &r_luid);
	bool create_session_d3d12(ID3D12Device *p_device, ID3D12CommandQueue *p_queue, void *p_hwnd);
#endif

	void destroy_session();
	void shutdown();

	// Drains the runtime's events. Begins/ends the session on READY/STOPPING.
	void poll_events(std::vector<SessionEvent> &r_events);

	// Frame loop. wait_frame -> begin_frame -> (render) -> end_frame.
	bool wait_frame();
	bool begin_frame();
	bool end_frame(const XrCompositionLayerBaseHeader *const *p_layers, uint32_t p_layer_count);

	// Locates the two views for the frame's predicted display time with the
	// rig chained. Returns false when the views could not be located.
	bool locate_views(const RigParams &p_rig, LocatedView r_views[2], bool &r_tracking);

	// 2D/3D. Only sends the request; the answer arrives as an event.
	bool request_display_mode(bool p_3d);
	const RenderingMode *get_active_mode() const;
	const std::vector<RenderingMode> &get_modes() const { return modes; }
	void refresh_modes(int32_t p_prefer_index = -1);
	void log_modes() const;

	bool is_session_running() const { return running; }
	bool is_lost() const { return lost; }
	bool should_render() const { return frame_state.shouldRender == XR_TRUE; }
	bool is_frame_waited() const { return frame_waited; }
	bool is_frame_begun() const { return frame_begun; }
	XrTime get_predicted_display_time() const { return frame_state.predictedDisplayTime; }

	bool has_view_rig() const { return view_rig_version != 0; }
	const DisplayInfo &get_display_info() const { return display_info; }
	// Reads the display's properties again. Until the display driver has
	// identified the panel the runtime reports zero sizes; it fills them in
	// later. Returns true when something changed.
	bool refresh_display_info();

	XrInstance get_instance() const { return instance; }
	XrSession get_session() const { return session; }
	XrSpace get_space() const { return space; }
	PFN_xrGetInstanceProcAddr get_proc_addr() const { return gipa; }

	// Resolves an instance function. Null when the runtime lacks it.
	PFN_xrVoidFunction get_function(const char *p_name) const;

private:
	bool resolve_core_functions();
	void handle_state(XrSessionState p_state, std::vector<SessionEvent> &r_events);
	// r_events null (a frame call): the loss is reported by the next poll_events.
	void mark_lost(const char *p_why, std::vector<SessionEvent> *r_events);

	PFN_xrGetInstanceProcAddr gipa = nullptr;
	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system_id = XR_NULL_SYSTEM_ID;
	XrSession session = XR_NULL_HANDLE;
	XrSpace space = XR_NULL_HANDLE;
	XrSessionState state = XR_SESSION_STATE_UNKNOWN;
	bool running = false;
	bool lost = false;
	// Lost in a frame call, SESSION_LOST not sent yet.
	bool loss_unreported = false;
	bool exit_requested = false;

	uint32_t view_rig_version = 0;
	uint32_t display_info_version = 0;
	bool warned_no_meters_to_virtual = false;
	DisplayInfo display_info;
	bool log_display_info_done = false;
	std::vector<RenderingMode> modes;
	int32_t pending_mode_request = -1; // -1 none, 0 = 2D, 1 = 3D

	XrFrameState frame_state = { XR_TYPE_FRAME_STATE };
	bool frame_waited = false;
	bool frame_begun = false;

	// Core functions.
	PFN_xrDestroyInstance xrDestroyInstance_ = nullptr;
	PFN_xrPollEvent xrPollEvent_ = nullptr;
	PFN_xrBeginSession xrBeginSession_ = nullptr;
	PFN_xrEndSession xrEndSession_ = nullptr;
	PFN_xrRequestExitSession xrRequestExitSession_ = nullptr;
	PFN_xrDestroySession xrDestroySession_ = nullptr;
	PFN_xrWaitFrame xrWaitFrame_ = nullptr;
	PFN_xrBeginFrame xrBeginFrame_ = nullptr;
	PFN_xrEndFrame xrEndFrame_ = nullptr;
	PFN_xrLocateViews xrLocateViews_ = nullptr;
	PFN_xrDestroySpace xrDestroySpace_ = nullptr;
	// DisplayXR functions.
	PFN_xrRequestDisplayModeDXR xrRequestDisplayModeDXR_ = nullptr;
	PFN_xrRequestDisplayRenderingModeDXR xrRequestDisplayRenderingModeDXR_ = nullptr;
	PFN_xrEnumerateDisplayRenderingModesDXR xrEnumerateDisplayRenderingModesDXR_ = nullptr;
};

} // namespace dxr
