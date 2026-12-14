// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_session.h"

#include <climits>
#include <cstring>

#ifdef _WIN32
#include "dxr_d3d12.h"
#endif

using namespace godot;

namespace dxr {

namespace {

// XR_DXR_view_rig: the rig descriptors as used here need spec 2;
// XrCameraRigDXR::metersToVirtual came with spec 3 (an older runtime ignores it).
constexpr uint32_t VIEW_RIG_MIN_SPEC = 2;
constexpr uint32_t VIEW_RIG_METERS_TO_VIRTUAL_SPEC = 3;
// XR_DXR_display_info: XrDisplayDesktopInfoDXR (the full panel rect) came with
// spec 18. From then on an all-zero rect means "unknown".
constexpr uint32_t DISPLAY_INFO_DESKTOP_RECT_SPEC = 18;

const char *denial_reason_text(int32_t p_reason) {
	switch (p_reason) {
		case XR_DISPLAY_MODE_DENIAL_REASON_WORKSPACE_OWNS_MODE_DXR:
			return "a workspace controller owns the display mode";
		case XR_DISPLAY_MODE_DENIAL_REASON_NOT_FOCUSED_DXR:
			return "only the focused app may switch the mode";
		case XR_DISPLAY_MODE_DENIAL_REASON_NO_DISPLAY_PROCESSOR_DXR:
			return "no display processor to apply it";
		case XR_DISPLAY_MODE_DENIAL_REASON_DISPLAY_PROCESSOR_REJECTED_DXR:
			return "the display refused the mode";
		case XR_DISPLAY_MODE_DENIAL_REASON_RELAY_OWNS_MODE_DXR:
			return "a relay owns the display mode";
		case XR_DISPLAY_MODE_DENIAL_REASON_VIEW_CONFIG_CANNOT_FILL_DXR:
			return "the mode needs more views than the session has";
		case XR_DISPLAY_MODE_DENIAL_REASON_WINDOW_HIDDEN_DXR:
			return "the window is hidden";
		default:
			return "unknown reason";
	}
}

} // namespace

namespace {

const char *state_name(XrSessionState p_state) {
	switch (p_state) {
		case XR_SESSION_STATE_IDLE:
			return "IDLE";
		case XR_SESSION_STATE_READY:
			return "READY";
		case XR_SESSION_STATE_SYNCHRONIZED:
			return "SYNCHRONIZED";
		case XR_SESSION_STATE_VISIBLE:
			return "VISIBLE";
		case XR_SESSION_STATE_FOCUSED:
			return "FOCUSED";
		case XR_SESSION_STATE_STOPPING:
			return "STOPPING";
		case XR_SESSION_STATE_LOSS_PENDING:
			return "LOSS_PENDING";
		case XR_SESSION_STATE_EXITING:
			return "EXITING";
		default:
			return "UNKNOWN";
	}
}

// Same choice as the Unreal plugin: the last 3D mode with two or more views,
// or the first 2D mode.
const RenderingMode *find_mode_for_kind(const std::vector<RenderingMode> &p_modes, bool p_3d) {
	const RenderingMode *found = nullptr;
	for (const RenderingMode &m : p_modes) {
		if (p_3d && m.hardware_3d && m.view_count >= 2) {
			found = &m;
		} else if (!p_3d && !m.hardware_3d) {
			return &m;
		}
	}
	return found;
}

} // namespace

PFN_xrVoidFunction Session::get_function(const char *p_name) const {
	if (!gipa || instance == XR_NULL_HANDLE) {
		return nullptr;
	}
	PFN_xrVoidFunction fn = nullptr;
	if (XR_FAILED(gipa(instance, p_name, &fn))) {
		return nullptr;
	}
	return fn;
}

bool Session::resolve_core_functions() {
#define DXR_RESOLVE(name)                                       \
	name##_ = reinterpret_cast<PFN_##name>(get_function(#name)); \
	if (!name##_) {                                             \
		log_error("the runtime has no " #name);                  \
		return false;                                           \
	}
	DXR_RESOLVE(xrDestroyInstance)
	DXR_RESOLVE(xrPollEvent)
	DXR_RESOLVE(xrBeginSession)
	DXR_RESOLVE(xrEndSession)
	DXR_RESOLVE(xrRequestExitSession)
	DXR_RESOLVE(xrDestroySession)
	DXR_RESOLVE(xrWaitFrame)
	DXR_RESOLVE(xrBeginFrame)
	DXR_RESOLVE(xrEndFrame)
	DXR_RESOLVE(xrLocateViews)
	DXR_RESOLVE(xrDestroySpace)
#undef DXR_RESOLVE
	return true;
}

bool Session::init_instance(const Runtime &p_runtime, const String &p_app_name) {
	gipa = p_runtime.get_proc_addr_func();
	if (!gipa) {
		return false;
	}

	PFN_xrEnumerateInstanceExtensionProperties enumerate_extensions = nullptr;
	gipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction *)&enumerate_extensions);
	PFN_xrCreateInstance create_instance = nullptr;
	gipa(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&create_instance);
	if (!enumerate_extensions || !create_instance) {
		log_error("the runtime does not export the OpenXR instance functions");
		return false;
	}

	uint32_t count = 0;
	enumerate_extensions(nullptr, 0, &count, nullptr);
	std::vector<XrExtensionProperties> props(count, { XR_TYPE_EXTENSION_PROPERTIES });
	enumerate_extensions(nullptr, count, &count, props.data());

	auto version_of = [&](const char *p_name) -> uint32_t {
		for (const XrExtensionProperties &p : props) {
			if (std::strcmp(p.extensionName, p_name) == 0) {
				return p.extensionVersion;
			}
		}
		return 0;
	};

	const char *required[] = {
		"XR_KHR_D3D12_enable",
		XR_DXR_WIN32_WINDOW_BINDING_EXTENSION_NAME,
		XR_DXR_DISPLAY_INFO_EXTENSION_NAME,
		// The plugin has no view math of its own: the runtime computes the
		// views from the rig (as in the Unity and Unreal plugins).
		XR_DXR_VIEW_RIG_EXTENSION_NAME,
	};
	std::vector<const char *> enabled;
	for (const char *name : required) {
		if (version_of(name) == 0) {
			log_error("the runtime does not support ", name, ". Update DisplayXR.");
			return false;
		}
		enabled.push_back(name);
	}
	view_rig_version = version_of(XR_DXR_VIEW_RIG_EXTENSION_NAME);
	if (view_rig_version < VIEW_RIG_MIN_SPEC) {
		log_error(XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ", (int64_t)view_rig_version, " is too old (spec ",
				(int64_t)VIEW_RIG_MIN_SPEC, " or later needed). Update DisplayXR.");
		return false;
	}
	display_info_version = version_of(XR_DXR_DISPLAY_INFO_EXTENSION_NAME);

	XrInstanceCreateInfo info = { XR_TYPE_INSTANCE_CREATE_INFO };
	CharString app = p_app_name.utf8();
	std::strncpy(info.applicationInfo.applicationName, app.length() > 0 ? app.get_data() : "Godot app",
			XR_MAX_APPLICATION_NAME_SIZE - 1);
	info.applicationInfo.applicationVersion = 1;
	std::strncpy(info.applicationInfo.engineName, "Godot Engine", XR_MAX_ENGINE_NAME_SIZE - 1);
	info.applicationInfo.engineVersion = (4u << 16) | 8u;
	info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
	info.enabledExtensionCount = (uint32_t)enabled.size();
	info.enabledExtensionNames = enabled.data();

	XrResult result = create_instance(&info, &instance);
	if (XR_FAILED(result)) {
		log_error("xrCreateInstance failed: ", xr_str(result));
		instance = XR_NULL_HANDLE;
		return false;
	}

	if (!resolve_core_functions()) {
		shutdown();
		return false;
	}

	PFN_xrGetSystem get_system = reinterpret_cast<PFN_xrGetSystem>(get_function("xrGetSystem"));
	XrSystemGetInfo system_info = { XR_TYPE_SYSTEM_GET_INFO };
	system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	result = get_system ? get_system(instance, &system_info, &system_id) : XR_ERROR_FUNCTION_UNSUPPORTED;
	if (XR_FAILED(result)) {
		log_error("xrGetSystem failed: ", xr_str(result), " (no DisplayXR display?)");
		shutdown();
		return false;
	}

	log_info("instance created; ", XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ", (int64_t)view_rig_version);
	display_info = DisplayInfo();
	log_display_info_done = false;
	refresh_display_info();
	return true;
}

bool Session::refresh_display_info() {
	PFN_xrGetSystemProperties get_props = reinterpret_cast<PFN_xrGetSystemProperties>(get_function("xrGetSystemProperties"));
	if (!get_props) {
		return false;
	}

	XrSystemProperties props = { XR_TYPE_SYSTEM_PROPERTIES };
	XrDisplayInfoDXR info = {};
	info.type = XR_TYPE_DISPLAY_INFO_DXR;
	XrDisplayDesktopPositionDXR pos = {};
	pos.type = XR_TYPE_DISPLAY_DESKTOP_POSITION_DXR;
	XrDisplayDesktopInfoDXR desk = {};
	desk.type = XR_TYPE_DISPLAY_DESKTOP_INFO_DXR;
	pos.next = &desk;
	info.next = &pos;
	props.next = &info;

	XrResult result = get_props(instance, system_id, &props);
	if (XR_FAILED(result)) {
		log_warn("xrGetSystemProperties failed: ", xr_str(result));
		return false;
	}

	DisplayInfo d;
	d.valid = info.displaySizeMeters.height > 0.0f && info.nominalViewerPositionInDisplaySpace.z > 0.0f;
	d.width_m = info.displaySizeMeters.width;
	d.height_m = info.displaySizeMeters.height;
	d.pixel_width = info.displayPixelWidth;
	d.pixel_height = info.displayPixelHeight;
	if (info.nominalViewerPositionInDisplaySpace.z > 0.0f) {
		d.nominal_viewer = info.nominalViewerPositionInDisplaySpace;
	}
	d.recommended_scale_x = info.recommendedViewScaleX > 0.0f ? info.recommendedViewScaleX : 0.5f;
	d.recommended_scale_y = info.recommendedViewScaleY > 0.0f ? info.recommendedViewScaleY : 0.5f;

	// The full rect (v18) says where the panel is; all zero means unknown, and
	// then the window is not moved. The origin-only struct (v16) reports (0, 0)
	// both for "primary monitor" and "unknown", so it is used only from a
	// runtime without the rect, and once the rest of the display info is known.
	if (desk.desktopRect.extent.width > 0 && desk.desktopRect.extent.height > 0) {
		d.has_desktop_origin = true;
		d.desktop_left = desk.desktopRect.offset.x;
		d.desktop_top = desk.desktopRect.offset.y;
		d.desktop_width = desk.desktopRect.extent.width;
		d.desktop_height = desk.desktopRect.extent.height;
	} else if (d.valid && display_info_version < DISPLAY_INFO_DESKTOP_RECT_SPEC) {
		d.has_desktop_origin = true;
		d.desktop_left = pos.left;
		d.desktop_top = pos.top;
	}

	// The recommended view scale follows the active mode; it is not logged.
	const DisplayInfo &o = display_info;
	const bool changed = d.valid != o.valid || d.width_m != o.width_m || d.height_m != o.height_m ||
			d.pixel_width != o.pixel_width || d.pixel_height != o.pixel_height ||
			d.nominal_viewer.x != o.nominal_viewer.x || d.nominal_viewer.y != o.nominal_viewer.y ||
			d.nominal_viewer.z != o.nominal_viewer.z || d.has_desktop_origin != o.has_desktop_origin ||
			d.desktop_left != o.desktop_left || d.desktop_top != o.desktop_top ||
			d.desktop_width != o.desktop_width || d.desktop_height != o.desktop_height;
	display_info = d;
	if (!changed && log_display_info_done) {
		return false;
	}
	log_display_info_done = true;

	if (!d.valid) {
		log_info("display size not known yet (the display driver has not identified the panel); defaults are used until it does.");
	} else {
		log_info("display ", d.width_m, " x ", d.height_m, " m, ", (int64_t)d.pixel_width, " x ", (int64_t)d.pixel_height,
				" px, nominal viewer z ", d.nominal_viewer.z, " m",
				d.has_desktop_origin ? String(", at desktop (") + String::num_int64(d.desktop_left) + ", " + String::num_int64(d.desktop_top) + ")" : String());
	}
	return changed;
}

#ifdef _WIN32
bool Session::get_d3d12_requirements(uint64_t &r_luid) {
	auto get_reqs = reinterpret_cast<PFN_xrGetD3D12GraphicsRequirementsKHR>(get_function("xrGetD3D12GraphicsRequirementsKHR"));
	if (!get_reqs) {
		return false;
	}
	GraphicsRequirementsD3D12 reqs = {};
	reqs.type = XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR;
	XrResult result = get_reqs(instance, system_id, &reqs);
	if (XR_FAILED(result)) {
		log_warn("xrGetD3D12GraphicsRequirementsKHR failed: ", xr_str(result));
		return false;
	}
	r_luid = pack_luid(reqs.adapterLuid);
	return true;
}

bool Session::create_session_d3d12(ID3D12Device *p_device, ID3D12CommandQueue *p_queue, void *p_hwnd) {
	destroy_session();
	if (instance == XR_NULL_HANDLE) {
		return false;
	}

	// OpenXR requires the requirements call before xrCreateSession.
	uint64_t luid = 0;
	get_d3d12_requirements(luid);

	PFN_xrCreateSession create_session = reinterpret_cast<PFN_xrCreateSession>(get_function("xrCreateSession"));
	PFN_xrCreateReferenceSpace create_space = reinterpret_cast<PFN_xrCreateReferenceSpace>(get_function("xrCreateReferenceSpace"));
	if (!create_session || !create_space) {
		return false;
	}

	XrWin32WindowBindingCreateInfoDXR window_binding = {};
	window_binding.type = XR_TYPE_WIN32_WINDOW_BINDING_CREATE_INFO_DXR;
	window_binding.windowHandle = p_hwnd;

	GraphicsBindingD3D12 graphics_binding = {};
	graphics_binding.type = XR_TYPE_GRAPHICS_BINDING_D3D12_KHR;
	graphics_binding.next = &window_binding;
	graphics_binding.device = p_device;
	graphics_binding.queue = p_queue;

	XrSessionCreateInfo info = { XR_TYPE_SESSION_CREATE_INFO };
	info.next = &graphics_binding;
	info.systemId = system_id;

	XrResult result = create_session(instance, &info, &session);
	if (XR_FAILED(result)) {
		log_error("xrCreateSession failed: ", xr_str(result));
		session = XR_NULL_HANDLE;
		return false;
	}

	XrReferenceSpaceCreateInfo space_info = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
	space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	space_info.poseInReferenceSpace.orientation.w = 1.0f;
	result = create_space(session, &space_info, &space);
	if (XR_FAILED(result)) {
		log_error("xrCreateReferenceSpace failed: ", xr_str(result));
		destroy_session();
		return false;
	}

	xrRequestDisplayModeDXR_ = reinterpret_cast<PFN_xrRequestDisplayModeDXR>(get_function("xrRequestDisplayModeDXR"));
	xrRequestDisplayRenderingModeDXR_ = reinterpret_cast<PFN_xrRequestDisplayRenderingModeDXR>(get_function("xrRequestDisplayRenderingModeDXR"));
	xrEnumerateDisplayRenderingModesDXR_ = reinterpret_cast<PFN_xrEnumerateDisplayRenderingModesDXR>(get_function("xrEnumerateDisplayRenderingModesDXR"));

	lost = false;
	loss_unreported = false;
	state = XR_SESSION_STATE_UNKNOWN;
	refresh_modes();
	log_modes();
	log_info("session created");
	return true;
}
#endif

void Session::destroy_session() {
	if (session == XR_NULL_HANDLE) {
		return;
	}
	if (running && xrRequestExitSession_ && xrPollEvent_ && xrEndSession_) {
		// xrEndSession is only valid in STOPPING: ask for it, drain once.
		if (XR_SUCCEEDED(xrRequestExitSession_(session))) {
			XrEventDataBuffer event = { XR_TYPE_EVENT_DATA_BUFFER };
			while (xrPollEvent_(instance, &event) == XR_SUCCESS) {
				if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
					state = ((XrEventDataSessionStateChanged *)&event)->state;
				}
				event = { XR_TYPE_EVENT_DATA_BUFFER };
			}
		}
		if (state == XR_SESSION_STATE_STOPPING) {
			xrEndSession_(session);
		}
	}
	running = false;
	frame_waited = false;
	frame_begun = false;
	if (space != XR_NULL_HANDLE && xrDestroySpace_) {
		xrDestroySpace_(space);
	}
	space = XR_NULL_HANDLE;
	if (xrDestroySession_) {
		xrDestroySession_(session);
	}
	session = XR_NULL_HANDLE;
	state = XR_SESSION_STATE_UNKNOWN;
	modes.clear();
	pending_mode_request = -1;
}

void Session::shutdown() {
	destroy_session();
	if (instance != XR_NULL_HANDLE && xrDestroyInstance_) {
		xrDestroyInstance_(instance);
	}
	instance = XR_NULL_HANDLE;
	system_id = XR_NULL_SYSTEM_ID;
	gipa = nullptr;
	lost = false;
	loss_unreported = false;
}

void Session::mark_lost(const char *p_why, std::vector<SessionEvent> *r_events) {
	if (lost) {
		return;
	}
	lost = true;
	running = false;
	log_warn("session lost (", p_why, "); continuing in 2D");
	if (r_events) {
		r_events->push_back({ SessionEvent::SESSION_LOST });
	} else {
		loss_unreported = true;
	}
}

void Session::handle_state(XrSessionState p_state, std::vector<SessionEvent> &r_events) {
	state = p_state;
	log_info("session state ", state_name(p_state));
	switch (p_state) {
		case XR_SESSION_STATE_READY: {
			XrSessionBeginInfo begin = { XR_TYPE_SESSION_BEGIN_INFO };
			// PRIMARY_STEREO: exactly two views, as in the Unity and Unreal plugins.
			begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			XrResult result = xrBeginSession_(session, &begin);
			if (XR_SUCCEEDED(result)) {
				running = true;
				refresh_modes();
				r_events.push_back({ SessionEvent::SESSION_STARTED });
			} else {
				log_error("xrBeginSession failed: ", xr_str(result));
			}
		} break;
		case XR_SESSION_STATE_STOPPING: {
			xrEndSession_(session);
			running = false;
			frame_waited = false;
			frame_begun = false;
			r_events.push_back({ SessionEvent::SESSION_STOPPED });
		} break;
		case XR_SESSION_STATE_EXITING: {
			running = false;
			if (!exit_requested) {
				exit_requested = true;
				r_events.push_back({ SessionEvent::EXIT_REQUESTED });
			}
		} break;
		case XR_SESSION_STATE_LOSS_PENDING: {
			mark_lost("LOSS_PENDING", &r_events);
		} break;
		default:
			break;
	}
}

void Session::poll_events(std::vector<SessionEvent> &r_events) {
	if (loss_unreported) {
		// Lost in xrWaitFrame / xrBeginFrame / xrEndFrame, which have no event
		// list: reported here, before the early return below.
		loss_unreported = false;
		r_events.push_back({ SessionEvent::SESSION_LOST });
	}
	if (instance == XR_NULL_HANDLE || !xrPollEvent_ || lost) {
		return;
	}
	XrEventDataBuffer event = { XR_TYPE_EVENT_DATA_BUFFER };
	XrResult result;
	// == XR_SUCCESS: XR_EVENT_UNAVAILABLE is a positive (success) code.
	while ((result = xrPollEvent_(instance, &event)) == XR_SUCCESS) {
		switch ((int64_t)event.type) {
			case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
				const XrEventDataSessionStateChanged *e = (const XrEventDataSessionStateChanged *)&event;
				if (e->session == session) {
					handle_state(e->state, r_events);
				}
			} break;
			case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING: {
				mark_lost("instance loss pending", &r_events);
			} break;
			case XR_TYPE_EVENT_DATA_RENDERING_MODE_CHANGED_DXR: {
				const XrEventDataRenderingModeChangedDXR *e = (const XrEventDataRenderingModeChangedDXR *)&event;
				refresh_modes((int32_t)e->currentModeIndex);
				const RenderingMode *m = get_active_mode();
				const bool is_3d = m && m->hardware_3d && m->view_count >= 2;
				pending_mode_request = -1;
				log_info("rendering mode ", (int64_t)e->previousModeIndex, " -> ", (int64_t)e->currentModeIndex,
						is_3d ? " (3D)" : " (2D)");
				r_events.push_back({ SessionEvent::MODE_CHANGED, is_3d ? 1 : 0 });
			} break;
			case XR_TYPE_EVENT_DATA_HARDWARE_DISPLAY_STATE_CHANGED_DXR: {
				const XrEventDataHardwareDisplayStateChangedDXR *e = (const XrEventDataHardwareDisplayStateChangedDXR *)&event;
				r_events.push_back({ SessionEvent::HARDWARE_STATE_CHANGED, e->hardwareDisplay3D ? 1 : 0 });
			} break;
			case XR_TYPE_EVENT_DATA_DISPLAY_MODE_REQUEST_DENIED_DXR: {
				const XrEventDataDisplayModeRequestDeniedDXR *e = (const XrEventDataDisplayModeRequestDeniedDXR *)&event;
				pending_mode_request = -1;
				if (e->reason == XR_DISPLAY_MODE_DENIAL_REASON_WINDOW_HIDDEN_DXR) {
					log_info("display mode request deferred: the window is hidden; the runtime applies it when the window is seen again.");
				} else {
					log_warn("display mode request denied: ", denial_reason_text((int32_t)e->reason), " (reason ", (int64_t)e->reason, ")");
				}
				r_events.push_back({ SessionEvent::MODE_REQUEST_DENIED, e->requestedHardware3D, (int32_t)e->reason });
			} break;
			case XR_TYPE_EVENT_DATA_RENDERING_MODE_TABLE_CHANGED_DXR: {
				// The user switched the screen's 3D kind, or the window moved to
				// a screen with other modes. Same active index, new layout; the
				// render target follows in the next update.
				const XrEventDataRenderingModeTableChangedDXR *e = (const XrEventDataRenderingModeTableChangedDXR *)&event;
				refresh_modes((int32_t)e->activeModeIndex);
				log_info("the rendering mode table changed:");
				log_modes();
			} break;
			default:
				break;
		}
		event = { XR_TYPE_EVENT_DATA_BUFFER };
	}
	if (result == XR_ERROR_INSTANCE_LOST) {
		mark_lost("instance lost", &r_events);
	}
}

bool Session::wait_frame() {
	if (!running || lost) {
		return false;
	}
	// A frame that was waited or begun but never ended (Godot skipped its
	// draw, e.g. while minimized) must be closed before the next wait.
	if (frame_waited && !frame_begun) {
		begin_frame();
	}
	if (frame_begun) {
		end_frame(nullptr, 0);
	}

	XrFrameWaitInfo wait = { XR_TYPE_FRAME_WAIT_INFO };
	frame_state = { XR_TYPE_FRAME_STATE };
	XrResult result = xrWaitFrame_(session, &wait, &frame_state);
	if (XR_FAILED(result)) {
		if (result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST) {
			mark_lost(result_name(result), nullptr);
		}
		frame_state.shouldRender = XR_FALSE;
		return false;
	}
	frame_waited = true;
	return true;
}

bool Session::begin_frame() {
	if (!frame_waited || lost) {
		return false;
	}
	XrFrameBeginInfo begin = { XR_TYPE_FRAME_BEGIN_INFO };
	XrResult result = xrBeginFrame_(session, &begin);
	frame_waited = false;
	if (XR_FAILED(result)) {
		if (result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST) {
			mark_lost(result_name(result), nullptr);
		}
		return false;
	}
	// XR_FRAME_DISCARDED is a success code: the frame is still ours to end.
	frame_begun = true;
	return true;
}

bool Session::end_frame(const XrCompositionLayerBaseHeader *const *p_layers, uint32_t p_layer_count) {
	if (!frame_begun) {
		return false;
	}
	frame_begun = false;
	XrFrameEndInfo end = { XR_TYPE_FRAME_END_INFO };
	end.displayTime = frame_state.predictedDisplayTime;
	end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
	end.layerCount = p_layer_count;
	end.layers = p_layers;
	XrResult result = xrEndFrame_(session, &end);
	if (XR_FAILED(result)) {
		if (result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST) {
			mark_lost(result_name(result), nullptr);
		} else {
			static int failures = 0;
			if (failures++ < 5) {
				log_warn("xrEndFrame failed: ", xr_str(result));
			}
		}
		return false;
	}
	return true;
}

bool Session::locate_views(const RigParams &p_rig, LocatedView r_views[2], bool &r_tracking) {
	r_tracking = false;
	if (!running || lost || frame_state.predictedDisplayTime == 0) {
		return false;
	}

	XrViewLocateInfo locate = { XR_TYPE_VIEW_LOCATE_INFO };
	locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
	locate.displayTime = frame_state.predictedDisplayTime;
	locate.space = space;

	// The rig pose is IDENTITY on purpose (as in the Unreal plugin): Godot
	// places the camera itself, so the views come back relative to the
	// camera (camera rig) or to the display plane (display rig), with an
	// unrotated off-axis fov.
	XrPosef identity = { { 0.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.0f } };

	XrCameraRigDXR camera_rig = {};
	camera_rig.type = XR_TYPE_CAMERA_RIG_DXR;
	XrDisplayRigDXR display_rig = {};
	display_rig.type = XR_TYPE_DISPLAY_RIG_DXR;

	if (p_rig.camera_centric) {
		camera_rig.pose = identity;
		camera_rig.ipdFactor = p_rig.ipd_factor;
		camera_rig.parallaxFactor = p_rig.parallax_factor;
		camera_rig.convergenceDiopters = p_rig.convergence_diopters;
		camera_rig.verticalFov = p_rig.vertical_fov;
		// XR_DXR_view_rig spec 3: keep the rig's gain at 1 at any convergence.
		// An older runtime ignores metersToVirtual and keeps the physical eye
		// spacing, so the option does nothing there; say so once.
		float m2v = 1.0f;
		const float nominal_z = display_info.nominal_viewer.z;
		if (p_rig.scale_depth_with_convergence && view_rig_version < VIEW_RIG_METERS_TO_VIRTUAL_SPEC) {
			if (!warned_no_meters_to_virtual) {
				warned_no_meters_to_virtual = true;
				log_warn("scale_depth_with_convergence needs ", XR_DXR_VIEW_RIG_EXTENSION_NAME, " spec ",
						(int64_t)VIEW_RIG_METERS_TO_VIRTUAL_SPEC, " or later; the runtime has spec ", (int64_t)view_rig_version,
						", so it is ignored. Update DisplayXR.");
			}
		} else if (p_rig.scale_depth_with_convergence && p_rig.convergence_diopters > 1.0e-4f && nominal_z > 0.0f) {
			m2v = 1.0f / (p_rig.convergence_diopters * nominal_z);
		}
		camera_rig.metersToVirtual = m2v;
		locate.next = &camera_rig;
	} else {
		display_rig.pose = identity;
		display_rig.virtualDisplayHeight = p_rig.virtual_display_height > 0.0f
				? p_rig.virtual_display_height
				: (display_info.height_m > 0.0f ? display_info.height_m : DEFAULT_DISPLAY_HEIGHT_M);
		display_rig.ipdFactor = p_rig.ipd_factor;
		display_rig.parallaxFactor = p_rig.parallax_factor;
		display_rig.perspectiveFactor = p_rig.perspective_factor;
		locate.next = &display_rig;
	}

	XrViewDisplayRawDXR raw = {};
	raw.type = XR_TYPE_VIEW_DISPLAY_RAW_DXR;
	XrViewState view_state = { XR_TYPE_VIEW_STATE };
	view_state.next = &raw;

	XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
	uint32_t count = 0;
	XrResult result = xrLocateViews_(session, &locate, &view_state, 2, &count, views);
	if (XR_FAILED(result) || count == 0) {
		static int failures = 0;
		if (failures++ < 5) {
			log_warn("xrLocateViews failed: ", xr_str(result), ", ", (int64_t)count, " view(s)");
		}
		return false;
	}
	for (uint32_t i = 0; i < 2; i++) {
		const XrView &v = views[i < count ? i : 0];
		r_views[i].pose = v.pose;
		r_views[i].fov = v.fov;
	}
	r_tracking = raw.isTracking == XR_TRUE;
	return true;
}

void Session::log_modes() const {
	for (const RenderingMode &m : modes) {
		log_info("mode ", (int64_t)m.index, " '", m.name, "': ", (int64_t)m.view_count, " view(s), tiles ",
				(int64_t)m.tile_columns, "x", (int64_t)m.tile_rows, ", scale ", m.scale_x, " x ", m.scale_y,
				m.hardware_3d ? ", 3D" : ", 2D", m.active ? " (active)" : "");
	}
}

void Session::refresh_modes(int32_t p_prefer_index) {
	if (!xrEnumerateDisplayRenderingModesDXR_ || session == XR_NULL_HANDLE) {
		return;
	}
	uint32_t count = 0;
	if (XR_FAILED(xrEnumerateDisplayRenderingModesDXR_(session, 0, &count, nullptr)) || count == 0) {
		return;
	}
	std::vector<XrDisplayRenderingModeInfoDXR> raw(count);
	for (XrDisplayRenderingModeInfoDXR &m : raw) {
		std::memset(&m, 0, sizeof(m));
		m.type = XR_TYPE_DISPLAY_RENDERING_MODE_INFO_DXR;
	}
	if (XR_FAILED(xrEnumerateDisplayRenderingModesDXR_(session, count, &count, raw.data()))) {
		return;
	}
	modes.clear();
	bool prefer_found = false;
	for (uint32_t i = 0; i < count; i++) {
		const XrDisplayRenderingModeInfoDXR &r = raw[i];
		RenderingMode m;
		m.index = r.modeIndex;
		m.name = String::utf8(r.modeName);
		m.view_count = r.viewCount;
		m.scale_x = r.viewScaleX > 0.0f ? r.viewScaleX : 1.0f;
		m.scale_y = r.viewScaleY > 0.0f ? r.viewScaleY : 1.0f;
		m.tile_columns = r.tileColumns > 0 ? r.tileColumns : 1;
		m.tile_rows = r.tileRows > 0 ? r.tileRows : 1;
		m.view_width = r.viewWidthPixels;
		m.view_height = r.viewHeightPixels;
		m.hardware_3d = r.hardwareDisplay3D == XR_TRUE;
		m.active = r.isActive == XR_TRUE;
		m.requestable = r.isRequestable == XR_TRUE;
		if (p_prefer_index >= 0 && (int32_t)m.index == p_prefer_index) {
			prefer_found = true;
		}
		modes.push_back(m);
	}
	// The event's index wins over isActive, which can lag the event.
	if (prefer_found) {
		for (RenderingMode &m : modes) {
			m.active = (int32_t)m.index == p_prefer_index;
		}
	}
}

const RenderingMode *Session::get_active_mode() const {
	for (const RenderingMode &m : modes) {
		if (m.active) {
			return &m;
		}
	}
	return nullptr;
}

bool Session::request_display_mode(bool p_3d) {
	if (session == XR_NULL_HANDLE || lost) {
		return false;
	}
	const XrDisplayModeDXR hw = p_3d ? XR_DISPLAY_MODE_3D_DXR : XR_DISPLAY_MODE_2D_DXR;

	const RenderingMode *target = find_mode_for_kind(modes, p_3d);
	if (!target || !xrRequestDisplayRenderingModeDXR_) {
		// Runtime without a mode table: the hardware request is the switch.
		return xrRequestDisplayModeDXR_ && XR_SUCCEEDED(xrRequestDisplayModeDXR_(session, hw));
	}

	pending_mode_request = p_3d ? 1 : 0;
	bool sent = false;
	// 1. The rendering mode of that kind: layout and view count.
	XrResult result = xrRequestDisplayRenderingModeDXR_(session, target->index);
	sent |= XR_SUCCEEDED(result);
	if (XR_FAILED(result)) {
		log_warn("xrRequestDisplayRenderingModeDXR(", (int64_t)target->index, ") failed: ", xr_str(result));
	}
	// 2. The hardware state (the lens), as the Unity and Unreal plugins do.
	if (xrRequestDisplayModeDXR_) {
		sent |= XR_SUCCEEDED(xrRequestDisplayModeDXR_(session, hw));
	}
	if (!sent) {
		pending_mode_request = -1;
	}
	return sent;
}

} // namespace dxr
