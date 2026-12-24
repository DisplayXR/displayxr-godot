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

#include <godot_cpp/variant/rect2i.hpp>
#include <godot_cpp/variant/string.hpp>

#include <vector>

namespace dxr {

// Used until the runtime knows the display (and in the editor, which runs no
// session): a 15.6" 16:9 panel seen from 60 cm.
constexpr float DEFAULT_DISPLAY_HEIGHT_M = 0.194f;
constexpr float DEFAULT_DISPLAY_ASPECT = 16.0f / 9.0f;
constexpr float DEFAULT_VIEWER_DISTANCE_M = 0.6f;

// The display rect a game window was last placed for, before the first
// placement. Not an all-zero rect: an older runtime reports a display at the
// desktop origin as (0, 0).
inline const godot::Rect2i WINDOW_NOT_PLACED = godot::Rect2i(0, 0, -1, -1);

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
	// False when the runtime fell back to the primary monitor without
	// finding a 3D panel there (the simulated display, for one).
	bool panel_confirmed = true;

	// The largest per-view size any mode of any screen needs (0 = unknown):
	// a swapchain of this size never has to grow.
	uint32_t max_view_width = 0;
	uint32_t max_view_height = 0;

	// Eye tracking modes the display offers (XrEyeTrackingModeCapabilityFlagsDXR;
	// 0 = no eye tracking) and the one used until the app asks for another.
	uint64_t eye_tracking_modes = 0;
	bool manual_eye_tracking_by_default = false;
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

// The rig descriptors for one xrLocateViews call. Kept by the caller so the
// chain stays valid while the runtime reads it.
struct RigChain {
	XrCameraRigDXR camera = {};
	XrDisplayRigDXR display = {};
};

// A located view: pose relative to the rig, off-axis fov.
struct LocatedView {
	XrPosef pose = { { 0, 0, 0, 1 }, { 0, 0, 0 } };
	XrFovf fov = { -0.5f, 0.5f, 0.3f, -0.3f };
};

// One xrLocateViews result.
struct LocatedFrame {
	LocatedView views[2];
	// The tracked eyes in metres, relative to the display centre (+X right,
	// +Y up, +Z toward the viewer). Nominal-viewer eyes while not tracking.
	XrVector3f physical_eyes[2] = {};
	// The eyes are live-tracked this frame (XrViewEyeTrackingStateDXR).
	bool tracking = false;
};

// Per-view render size and view count for a window, in the active mode.
struct ViewLayout {
	int32_t width = 0;
	int32_t height = 0;
	uint32_t views = 2;
};

// Metadata of an atlas capture (XR_DXR_atlas_capture).
struct AtlasCapture {
	uint32_t atlas_width = 0;
	uint32_t atlas_height = 0;
	uint32_t view_width = 0;
	uint32_t view_height = 0;
	uint32_t tile_columns = 0;
	uint32_t tile_rows = 0;
};

// Events the interface turns into Godot signals.
struct SessionEvent {
	enum Type {
		SESSION_STARTED, // the session runs; requests are answered from now on
		MODE_CHANGED, // value = is 3D
		MODE_REQUEST_DENIED, // value = requested 3D, reason = XrDisplayModeDenialReasonDXR
		HARDWARE_STATE_CHANGED, // value = hardware 3D
		EYE_TRACKING_CHANGED, // value = tracking
		SESSION_STOPPED,
		SESSION_LOST,
		EXIT_REQUESTED,
	};
	Type type;
	int32_t value = 0;
	int32_t reason = 0;
};

// Extra structs on the xrLocateViews call of locate_views() (the cursor
// depth hint, a display zone), so features stay in their own files.
class LocateHook {
public:
	// Puts structs in front of r_locate.next and r_state.next (kept valid
	// until after_locate) and may change r_locate.space.
	virtual void before_locate(XrViewLocateInfo &r_locate, XrViewState &r_state) = 0;
	// p_located: the call succeeded, so the output structs are filled.
	virtual void after_locate(bool p_located) = 0;

protected:
	~LocateHook() = default;
};

class Session {
public:
	~Session() { shutdown(); }

	// Instance, system and display info. No graphics yet. p_optional: more
	// extensions to enable, each only if the runtime offers it (hands and
	// controllers, cursor depth, display zones; their users check the version
	// with extension_version()).
	bool init_instance(const Runtime &p_runtime, const godot::String &p_app_name,
			const std::vector<const char *> &p_optional = std::vector<const char *>());

	// Uses an instance and a session someone else made (Godot's OpenXR
	// module). The session is then only read from: no xrBeginSession, no
	// frame loop, and nothing of theirs is destroyed here. p_atlas_capture:
	// the instance has XR_DXR_atlas_capture enabled.
	bool attach_instance(PFN_xrGetInstanceProcAddr p_gipa, XrInstance p_instance, XrSystemId p_system_id, bool p_atlas_capture);
	bool attach_session(XrSession p_session);

	// Version of an instance extension the runtime offers, 0 if it does not.
	static uint32_t extension_version(PFN_xrGetInstanceProcAddr p_gipa, const char *p_name);

#ifdef _WIN32
	// Adapter the runtime wants the D3D12 device on (LUID packed, see dxr_d3d12.h).
	bool get_d3d12_requirements(uint64_t &r_luid);
	bool create_session_d3d12(ID3D12Device *p_device, ID3D12CommandQueue *p_queue, void *p_hwnd);
#endif

	void destroy_session();
	void shutdown();

	// Drains the runtime's events. Begins/ends the session on READY/STOPPING.
	void poll_events(std::vector<SessionEvent> &r_events);
	// One event. Returns true when it was a DisplayXR event (consumed here).
	bool handle_event(const XrEventDataBuffer &p_event, std::vector<SessionEvent> &r_events);
	// Godot's OpenXR module path: the session went without an event.
	void report_lost(const char *p_why, std::vector<SessionEvent> &r_events);

	// Frame loop. wait_frame -> begin_frame -> (render) -> end_frame.
	bool wait_frame();
	bool begin_frame();
	bool end_frame(const XrCompositionLayerBaseHeader *const *p_layers, uint32_t p_layer_count);

	// Locates the two views for the frame's predicted display time (or
	// p_display_time) with the rig chained, and p_hook's structs. Returns
	// false when the views could not be located.
	bool locate_views(const RigParams &p_rig, LocatedFrame &r_frame, XrTime p_display_time = 0, LocateHook *p_hook = nullptr);
	// Fills r_chain for p_rig and returns the struct to chain on
	// XrViewLocateInfo::next (its own next is p_next).
	const void *build_rig_chain(const RigParams &p_rig, RigChain &r_chain, const void *p_next = nullptr) const;

	// 2D/3D. Only sends the request; the answer arrives as an event (a mode
	// change, or one denial per request). request_display_mode() sends both
	// parts at once: the rendering mode of that kind (layout, view count) and
	// the hardware state (the lens). The smooth switch sends them apart.
	bool request_display_mode(bool p_3d);
	bool request_rendering_mode(bool p_3d);
	bool request_hardware_mode(bool p_3d);
	// The runtime has a rendering mode of that kind to request; without one
	// the hardware request is the whole switch.
	bool has_rendering_mode(bool p_3d) const;
	const RenderingMode *get_active_mode() const;
	// Per-view size and view count for a window of p_width x p_height: the
	// window x the active mode's view scale; a one-tile mode (2D) shows only
	// view 0, so it has one view.
	ViewLayout layout_for_window(int32_t p_width, int32_t p_height) const;
	// The largest view scale of any mode (a swapchain that fits it fits all).
	void get_max_view_scale(float &r_x, float &r_y) const;

	// Managed (the runtime handles tracking loss) or manual (the app does).
	bool request_eye_tracking_mode(bool p_manual);
	// The mode in effect: the display's default until a request takes.
	bool is_eye_tracking_manual() const { return eye_tracking_manual; }

	// Writes the atlas the runtime composes to <p_path_prefix>_atlas_*.png at
	// the next submitted frame. p_projection_only: without UI layers.
#ifdef __ANDROID__
	// The runtime's service captures on Windows only.
	bool can_capture_atlas() const { return false; }
#else
	bool can_capture_atlas() const { return xrCaptureAtlasDXR_ != nullptr; }
#endif
	bool capture_atlas(const char *p_path_prefix, bool p_projection_only, AtlasCapture &r_capture);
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
	// Once a frame: asks again about once a second while the size is unknown.
	// Returns true when something changed.
	bool poll_display_info();
	// Changes whenever the display info or the mode table does.
	uint32_t get_info_generation() const { return info_generation; }

	XrInstance get_instance() const { return instance; }
	XrSystemId get_system_id() const { return system_id; }
	XrSession get_session() const { return session; }
	XrSpace get_space() const { return space; }

	// Resolves an instance function. Null when the runtime lacks it.
	PFN_xrVoidFunction get_function(const char *p_name) const;

private:
	bool resolve_core_functions();
	// Reference space and DisplayXR mode functions, once the session exists.
	bool finish_session_setup();
	void handle_state(XrSessionState p_state, std::vector<SessionEvent> &r_events);
	// r_events null (a frame call): the loss is reported by the next poll_events.
	void mark_lost(const char *p_why, std::vector<SessionEvent> *r_events);
	// At READY: the table as it is at the first begin; after that, the same
	// table with this session's last mode kept active.
	void refresh_modes_at_begin();

	PFN_xrGetInstanceProcAddr gipa = nullptr;
	bool owns_instance = true;
	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system_id = XR_NULL_SYSTEM_ID;
	XrSession session = XR_NULL_HANDLE;
	XrSpace space = XR_NULL_HANDLE;
	XrSessionState state = XR_SESSION_STATE_UNKNOWN;
	bool running = false;
	bool lost = false;
	// The session has begun once (READY handled) since it was created.
	bool has_begun = false;
	// Lost in a frame call, SESSION_LOST not sent yet.
	bool loss_unreported = false;
	bool exit_requested = false;

	uint32_t view_rig_version = 0;
	uint32_t display_info_version = 0;
	mutable bool warned_no_meters_to_virtual = false;
	bool atlas_capture_enabled = false;
	DisplayInfo display_info;
	bool log_display_info_done = false;
	int display_info_poll_frames = 0;
	uint32_t info_generation = 0;
	std::vector<RenderingMode> modes;
	// The 2D/3D request not answered yet (-1 none, 0 = 2D, 1 = 3D). One
	// request sends two calls; only its first denial is reported.
	int32_t pending_mode_request = -1;
	bool eye_tracking_manual = false;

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
	PFN_xrRequestEyeTrackingModeDXR xrRequestEyeTrackingModeDXR_ = nullptr;
	PFN_xrCaptureAtlasDXR xrCaptureAtlasDXR_ = nullptr;
};

} // namespace dxr
