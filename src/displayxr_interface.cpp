// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_interface.h"

#include "displayxr_openxr.h"
#include "displayxr_window_ui.h"
#include "dxr_platform.h"
#include "dxr_settings.h"
#include "dxr_wayland.h"

#include <godot_cpp/classes/canvas_layer.hpp>
#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/dir_access.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/viewport_texture.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/xr_server.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/projection.hpp>

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#include "dxr_d3d12.h"
#endif

using namespace godot;

namespace {

const char *SETTING_MOVE_TO_DISPLAY = "displayxr/window/move_to_display";
const char *SETTING_FULLSCREEN = "displayxr/window/fullscreen_on_display";
const char *SETTING_DISABLE_VSYNC = "displayxr/rendering/disable_vsync";
const char *SETTING_MODE_SWITCH_SECONDS = "displayxr/rendering/mode_switch_seconds";
const char *SETTING_KEEP_2D_SIZE = "displayxr/rendering/keep_2d_size";
// The Unity plugin's and the DisplayXR test apps' ramp.
constexpr float DEFAULT_MODE_SWITCH_SECONDS = 0.18f;
// After a restore from minimize the views stay flat this long before the 3D
// eases in: Windows plays its restore animation from a snapshot of the window
// meanwhile, and an ease that ran then was over before the window showed.
constexpr uint64_t RESTORE_HOLD_USEC = 300000;
// A start over a 2D picture holds and eases in the same way. The hold counts
// from the second frame with views: Godot rebuilds the render target in the
// first, which can take 0.1 s or more.
constexpr int START_HOLD_FRAMES = 2;

// Wayland: mailbox V-Sync that held this many frames was there to hold.
constexpr int VSYNC_HELD_FRAMES = 10;
constexpr int VSYNC_MAX_RETRIES = 3;

// The game already shows its own image, in 2D: not so while it launches.
bool is_game_showing() {
	return Engine::get_singleton()->get_frames_drawn() > 0;
}

// Render target changes (window resize, 2D/3D switch) take effect once the
// wanted size has been stable this many frames, so a window drag does not
// rebuild the swapchain every frame.
constexpr int STABLE_FRAMES_BEFORE_RESIZE = 3;

// After STOPPING the runtime normally answers xrEndSession with READY (the
// session goes on) or EXITING (the app quits) at once. A session that stays
// stopped this long leaves the child window over a game that renders nothing,
// so the game goes back to 2D.
constexpr int64_t STOPPED_FALLBACK_MS = 3000;

bool get_setting_bool(const char *p_name, bool p_default) {
	return (bool)dxr::get_setting(p_name, p_default);
}

} // namespace

DisplayXRInterface *DisplayXRInterface::singleton = nullptr;

DisplayXRInterface::DisplayXRInterface() :
		rig_tracker_name("head") {
	singleton = this;
	mode_switch.configure((float)dxr::get_setting(SETTING_MODE_SWITCH_SECONDS, DEFAULT_MODE_SWITCH_SECONDS));
}

DisplayXRInterface::~DisplayXRInterface() {
	// register_types uninitializes the interface before it is freed; this
	// only covers an interface that was never removed.
	initialized = false;
	teardown();
	if (singleton == this) {
		singleton = nullptr;
	}
}

void DisplayXRInterface::_bind_methods() {
	ClassDB::bind_static_method("DisplayXRInterface", D_METHOD("get_singleton"), &DisplayXRInterface::get_singleton_ref);
	ClassDB::bind_static_method("DisplayXRInterface", D_METHOD("is_runtime_available"), &DisplayXRInterface::is_runtime_available);
	ClassDB::bind_static_method("DisplayXRInterface", D_METHOD("get_plugin_version"), &DisplayXRInterface::get_plugin_version);
	ClassDB::bind_method(D_METHOD("is_session_running"), &DisplayXRInterface::is_session_running);
	ClassDB::bind_method(D_METHOD("call_when_running", "callable"), &DisplayXRInterface::call_when_running);
	ClassDB::bind_method(D_METHOD("is_display_3d"), &DisplayXRInterface::is_display_3d);
	ClassDB::bind_method(D_METHOD("request_display_mode", "mode_3d"), &DisplayXRInterface::request_display_mode);
	ClassDB::bind_method(D_METHOD("is_mode_switching"), &DisplayXRInterface::is_mode_switching);
	ClassDB::bind_method(D_METHOD("set_mode_switch_seconds", "seconds"), &DisplayXRInterface::set_mode_switch_seconds);
	ClassDB::bind_method(D_METHOD("get_mode_switch_seconds"), &DisplayXRInterface::get_mode_switch_seconds);
	ClassDB::bind_method(D_METHOD("get_display_info"), &DisplayXRInterface::get_display_info);
	ClassDB::bind_method(D_METHOD("is_eye_tracking"), &DisplayXRInterface::is_eye_tracking);
	ClassDB::bind_method(D_METHOD("get_eye_tracking_mode"), &DisplayXRInterface::get_eye_tracking_mode);
	ClassDB::bind_method(D_METHOD("request_eye_tracking_mode", "mode"), &DisplayXRInterface::request_eye_tracking_mode);
	ClassDB::bind_method(D_METHOD("get_eye_positions"), &DisplayXRInterface::get_eye_positions);
	ClassDB::bind_method(D_METHOD("get_viewer_position"), &DisplayXRInterface::get_viewer_position);
	ClassDB::bind_method(D_METHOD("get_physical_eye_positions"), &DisplayXRInterface::get_physical_eye_positions);
	ClassDB::bind_method(D_METHOD("capture_atlas", "path_prefix", "projection_only"), &DisplayXRInterface::capture_atlas, DEFVAL(String()), DEFVAL(true));

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mode_switch_seconds", PROPERTY_HINT_RANGE, "0,2,0.01,suffix:s"), "set_mode_switch_seconds", "get_mode_switch_seconds");

	ADD_SIGNAL(MethodInfo("session_started"));
	ADD_SIGNAL(MethodInfo("atlas_saved", PropertyInfo(Variant::STRING, "path")));
	ADD_SIGNAL(MethodInfo("atlas_capture_failed", PropertyInfo(Variant::STRING, "message")));
	ADD_SIGNAL(MethodInfo("session_stopped"));
	ADD_SIGNAL(MethodInfo("session_lost"));
	ADD_SIGNAL(MethodInfo("display_mode_changed", PropertyInfo(Variant::BOOL, "is_3d")));
	ADD_SIGNAL(MethodInfo("display_mode_request_denied", PropertyInfo(Variant::BOOL, "requested_3d"),
			PropertyInfo(Variant::INT, "reason", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CLASS_IS_ENUM, "DisplayXRInterface.ModeRequestDenial")));
	ADD_SIGNAL(MethodInfo("hardware_display_state_changed", PropertyInfo(Variant::BOOL, "is_3d")));
	ADD_SIGNAL(MethodInfo("eye_tracking_changed", PropertyInfo(Variant::BOOL, "is_tracking"),
			PropertyInfo(Variant::INT, "mode", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CLASS_IS_ENUM, "DisplayXRInterface.EyeTrackingMode")));

	BIND_ENUM_CONSTANT(EYE_TRACKING_MANAGED);
	BIND_ENUM_CONSTANT(EYE_TRACKING_MANUAL);
	BIND_ENUM_CONSTANT(DENIED_UNKNOWN);
	BIND_ENUM_CONSTANT(DENIED_WORKSPACE_OWNS_MODE);
	BIND_ENUM_CONSTANT(DENIED_NOT_FOCUSED);
	BIND_ENUM_CONSTANT(DENIED_NO_DISPLAY_PROCESSOR);
	BIND_ENUM_CONSTANT(DENIED_BY_DISPLAY);
	BIND_ENUM_CONSTANT(DENIED_RELAY_OWNS_MODE);
	BIND_ENUM_CONSTANT(DENIED_TOO_FEW_VIEWS);
	BIND_ENUM_CONSTANT(DENIED_WINDOW_HIDDEN);

	bind_feature_methods();
}

void DisplayXRInterface::register_project_settings() {
	dxr::add_setting(SETTING_MOVE_TO_DISPLAY, true);
	dxr::add_setting(SETTING_FULLSCREEN, true);
	dxr::add_setting(SETTING_DISABLE_VSYNC, true);
	dxr::add_setting(SETTING_PER_MONITOR_DPI, true);
	dxr::add_setting(SETTING_MODE_SWITCH_SECONDS, DEFAULT_MODE_SWITCH_SECONDS, PROPERTY_HINT_RANGE, "0,2,0.01,suffix:s");
	dxr::add_setting(SETTING_KEEP_2D_SIZE, true);
	DisplayXRFeatures::register_project_settings();
}

StringName DisplayXRInterface::_get_name() const {
	return StringName("DisplayXR");
}

uint32_t DisplayXRInterface::_get_capabilities() const {
	return XRInterface::XR_MONO | XRInterface::XR_STEREO;
}

bool DisplayXRInterface::_is_initialized() const {
	return initialized;
}

bool DisplayXRInterface::check_renderer() const {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (!rs || !rs->get_rendering_device()) {
		dxr::log_error("the plugin's own session needs Forward+ or Mobile on Direct3D 12. For the Compatibility renderer, turn on XR > OpenXR > Enabled.");
		return false;
	}
	const String driver = rs->get_current_rendering_driver_name();
	if (driver != "d3d12") {
		dxr::log_error("the plugin's own session needs the Direct3D 12 driver, but Godot runs on '", driver,
				"'. Set Rendering > Rendering Device > Driver (Windows) to d3d12, or turn on XR > OpenXR > Enabled for any driver.");
		return false;
	}
	// Godot compiles the multiview shaders that draw both views only with XR
	// on: --xr-mode on, or without --xr-mode, XR > Shaders > Enabled.
	const int xr_mode = dxr::xr_mode_argument();
	const bool xr_shaders = xr_mode >= 0 ? xr_mode == 1 : get_setting_bool("xr/shaders/enabled", false);
	if (!xr_shaders) {
		if (xr_mode == 0) {
			dxr::log_error("--xr-mode off also turns off Godot's XR shaders, which the plugin's own session needs. Leave --xr-mode out; with XR > OpenXR > Enabled off the plugin runs its own session.");
		} else {
			dxr::log_error("the plugin's own session needs XR > Shaders > Enabled on.");
		}
		return false;
	}
	if (dxr::is_render_thread_separate()) {
		dxr::log_error("DisplayXR does not support the separate render thread yet; set Rendering > Driver > Thread Model to Safe.");
		return false;
	}
	return true;
}

bool DisplayXRInterface::_initialize() {
	if (initialized) {
		return true;
	}
	session_fell_back = false;
	if (Engine::get_singleton()->is_editor_hint()) {
		dxr::log_info("not started in the editor; run the project to see 3D.");
		return false;
	}
	if (DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton()) {
		// Godot's OpenXR module is on: it owns the runtime and the session.
		return initialize_on_openxr_module(ext);
	}
#ifndef _WIN32
	dxr::log_warn("on this platform DisplayXR runs on Godot's OpenXR module: turn on Project Settings > XR > OpenXR > Enabled. Continuing in 2D.");
	return false;
#endif
	if (!check_renderer()) {
		return false;
	}
	keep_2d_size = get_setting_bool(SETTING_KEEP_2D_SIZE, true);

	rd = RenderingServer::get_singleton()->get_rendering_device();
	d3d_device = (ID3D12Device *)rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0);
	d3d_queue = (ID3D12CommandQueue *)rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0);
	if (!d3d_device || !d3d_queue) {
		dxr::log_error("could not get Godot's D3D12 device and queue.");
		teardown();
		return false;
	}
#ifdef _WIN32
	// The session runs on Godot's device, so the runtime must pick Godot's
	// GPU. It reads DXR_D3D_FORCE_GPU at the graphics requirements call; set
	// before the DLL loads, so its CRT sees it however it links.
	const uint64_t godot_luid = dxr::pack_luid(d3d_device->GetAdapterLuid());
	dxr::steer_runtime_to_adapter(godot_luid);
#endif

	if (!runtime.load()) {
		dxr::log_warn("runtime not found; continuing in 2D.");
		teardown();
		return false;
	}

	// Optional extensions: hands and controllers, the depth cursor, display
	// zones and Local2D layers, each enabled only if the runtime offers it.
	std::vector<const char *> optional_extensions;
	input.add_instance_extensions(runtime.get_proc_addr_func(), optional_extensions);
	const DisplayXRFeatures::Extensions feature_extensions = DisplayXRFeatures::pick_extensions(runtime.get_proc_addr_func(), optional_extensions);
	if (!session.init_instance(runtime, dxr::get_setting("application/config/name", String()), optional_extensions)) {
		teardown();
		return false;
	}

#ifdef _WIN32
	uint64_t want_luid = 0;
	if (session.get_d3d12_requirements(want_luid) && want_luid != 0 && want_luid != godot_luid) {
		// The image would cross adapters. In the Unity plugin that presented
		// black while the session looked healthy (displayxr-unity #240), so
		// the session is not started (as there, #241).
		dxr::log_error("Godot renders on another GPU than the one the runtime uses, so nothing would reach the 3D display; continuing in 2D. ",
				"Run Godot on the runtime's GPU (Windows Settings > System > Display > Graphics, or --gpu-index), ",
				"or point the runtime at Godot's GPU with DXR_D3D_FORCE_GPU.");
		teardown();
		return false;
	}
#endif

	place_window_on_display(session.get_display_info(), window_placed);

	DisplayServer *ds = DisplayServer::get_singleton();
	void *game_hwnd = (void *)ds->window_get_native_handle(DisplayServer::WINDOW_HANDLE, 0);
	if (!overlay.create(game_hwnd)) {
		teardown();
		return false;
	}
	if (is_game_showing()) {
		// Making the session takes a while, and the child window is empty
		// until the runtime presents the first frames.
		overlay.show_covered();
	} else {
		overlay.show();
	}

#ifdef _WIN32
	if (!session.create_session_d3d12(d3d_device, d3d_queue, overlay.get_hwnd())) {
		teardown();
		return false;
	}
#endif
	features.attach(&session, &frame_views, feature_extensions);
	begin_flat_start();

	add_rig_tracker(StringName("head"));
	// Hands and controllers: action set, bindings, attach, trackers.
	input.start(runtime.get_proc_addr_func(), session);
	window_layers.set_factory([this](uint32_t p_width, uint32_t p_height) {
		return dxr::make_layer_swapchain(session, dxr::GraphicsApi::D3D12, p_width, p_height);
	});

	initialized = true;
	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server->get_primary_interface().ptr() != this) {
		xr_server->set_primary_interface(Ref<XRInterface>(this));
	}

	update_render_target(true);
	dxr::log_info("started (plugin ", DXR_PLUGIN_VERSION, ").");
	return true;
}

bool DisplayXRInterface::initialize_on_openxr_module(DisplayXROpenXRExtension *p_extension) {
	XRServer *xr_server = XRServer::get_singleton();
	Ref<XRInterface> openxr = xr_server->find_interface("OpenXR");
	if (openxr.is_null() || !openxr->is_initialized() || !p_extension->is_active()) {
		dxr::log_warn("Godot's OpenXR module is on, but it is not running a DisplayXR session; continuing in 2D.");
		return false;
	}

	if (dxr::is_render_thread_separate()) {
		return false; // the wrapper has said why
	}
	// Not "head": on this path that tracker follows the runtime's head pose.
	add_rig_tracker(StringName(DisplayXROpenXRExtension::RIG_TRACKER));

	openxr_module = true;
	initialized = true;
	begin_flat_start();
	p_extension->interface_started();
	if (p_extension->get_session().is_session_running()) {
		// Godot's session ran before the interface started: its start event
		// went by. Scripts waiting for it (call_when_running()) hear it at the
		// end of the frame.
		set_vsync_for_session(true);
		apply_queued_requests();
		call_deferred("emit_signal", "session_started");
	}
	dxr::log_info("started on Godot's OpenXR module (", RenderingServer::get_singleton()->get_current_rendering_driver_name(), ", plugin ", DXR_PLUGIN_VERSION, ").");
	return true;
}

void DisplayXRInterface::begin_flat_start() {
	if (!is_game_showing()) {
		return; // no 2D picture to ease from
	}
	mode_switch.snap(0.0f);
	start_hold_frames = START_HOLD_FRAMES;
	// The last rig, flat, until the rig node sends its own: a script that
	// starts the interface itself renders a frame first.
	apply_rig();
}

void DisplayXRInterface::add_rig_tracker(const StringName &p_name) {
	// XRCamera3D only asks for its views while a tracker of its name exists.
	// The tracker never gets a pose, so the rig node stays where the scene
	// puts it.
	rig_tracker_name = p_name;
	rig_tracker.instantiate();
	rig_tracker->set_tracker_type(XRServer::TRACKER_HEAD);
	rig_tracker->set_tracker_name(p_name);
	XRServer::get_singleton()->add_tracker(rig_tracker);
}

void DisplayXRInterface::set_vsync_for_session(bool p_running) {
	// While the session runs, xrWaitFrame paces the loop and Godot's own vsync
	// on top would halve it. Otherwise nothing paces it: vsync comes back.
	DisplayServer *ds = DisplayServer::get_singleton();
	if (!ds) {
		return;
	}
	// Under Wayland the runtime's sub-surface covers the game window's own
	// surface, and a compositor sends a covered surface no frame callbacks
	// (Mutter). Godot's present waits for them in FIFO mode (V-Sync on, or
	// off where the compositor offers no tearing and Godot falls back to it),
	// and its emulated V-Sync for a second: mailbox never waits for one.
	const DisplayXROpenXRExtension *ext = openxr_module ? DisplayXROpenXRExtension::get_singleton() : nullptr;
	const bool wayland_weave = ext && ext->shows_in_wayland_window();
	const DisplayServer::VSyncMode session_mode = wayland_weave ? DisplayServer::VSYNC_MAILBOX : DisplayServer::VSYNC_DISABLED;
	if (p_running) {
		vsync_restore_deferred = false; // running again: the session's mode stays
	}
	if (p_running && !vsync_changed && (wayland_weave || get_setting_bool(SETTING_DISABLE_VSYNC, true))) {
		previous_vsync = ds->window_get_vsync_mode(0);
		vsync_for_wayland_weave = wayland_weave; // also if mailbox is the game's own: kept so
		vsync_mailbox_frames = 0;
		vsync_mailbox_held = false;
		vsync_retries = 0;
		vsync_game_enabled = false;
		if (previous_vsync != session_mode) {
			ds->window_set_vsync_mode(session_mode, 0);
			vsync_changed = true;
			if (wayland_weave) {
				dxr::log_info("Wayland: V-Sync is mailbox while the session runs (the 3D image covers the game window's own surface).");
			}
		}
	} else if (!p_running && !vsync_changed) {
		vsync_for_wayland_weave = false;
	} else if (!p_running) {
#if defined(__linux__) && !defined(__ANDROID__)
		// The game's own mode can wait for frame callbacks: not while the
		// sub-surface's last frame still covers the window. The wrapper calls
		// restore_vsync_if_uncovered() once it does not.
		const DisplayXROpenXRExtension *wrapper = DisplayXROpenXRExtension::get_singleton();
		if (vsync_for_wayland_weave && wrapper && wrapper->wayland_covers_window()) {
			vsync_restore_deferred = true;
			return;
		}
#endif
		ds->window_set_vsync_mode(previous_vsync, 0);
		vsync_changed = false;
		vsync_for_wayland_weave = false;
		vsync_restore_deferred = false;
	}
}

void DisplayXRInterface::keep_wayland_vsync() {
	// A game that sets its V-Sync while the session runs (an options menu)
	// would wait for frame callbacks that do not come (above): its choice is
	// kept for the end of the session, and mailbox stays until then.
	if (!vsync_for_wayland_weave || vsync_restore_deferred) {
		return;
	}
	DisplayServer *ds = DisplayServer::get_singleton();
	const DisplayServer::VSyncMode mode = ds->window_get_vsync_mode(0);
	if (mode == DisplayServer::VSYNC_MAILBOX) {
		if (vsync_mailbox_frames < VSYNC_HELD_FRAMES && ++vsync_mailbox_frames == VSYNC_HELD_FRAMES) {
			vsync_mailbox_held = true;
			if (vsync_game_enabled) {
				previous_vsync = DisplayServer::VSYNC_ENABLED;
				vsync_game_enabled = false;
			}
		}
		return;
	}
	if (mode == DisplayServer::VSYNC_ENABLED && !vsync_mailbox_held) {
		// Set by the game, or by Godot, which falls back to it at once where
		// there is no mailbox: then trying again does not help.
		if (vsync_retries >= VSYNC_MAX_RETRIES) {
			return;
		}
		vsync_retries++;
		vsync_game_enabled = true;
	} else {
		previous_vsync = mode;
		vsync_game_enabled = false;
	}
	ds->window_set_vsync_mode(DisplayServer::VSYNC_MAILBOX, 0);
	vsync_changed = true;
	vsync_mailbox_frames = 0;
	dxr::log_info("Wayland: the game's new V-Sync mode applies when DisplayXR stops; it is mailbox until then.");
}

void DisplayXRInterface::restore_vsync_if_uncovered() {
	if (vsync_restore_deferred) {
		vsync_restore_deferred = false;
		set_vsync_for_session(false);
	}
}

void DisplayXRInterface::_uninitialize() {
	// The game stopped it: no restart at the next focus.
	session_fell_back = false;
	teardown();
}

void DisplayXRInterface::teardown() {
	update_root_canvas(false);
	update_root_3d(false);
	update_window_layers_target(false);
	features.detach(initialized);
	if (openxr_module) {
		// Godot's session goes on without DisplayXR: the wrapper stops
		// changing its frames (is_in_use()), and the OS cursor comes back.
		if (DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton()) {
			ext->interface_stopped();
		}
	}
	if (swapchain.is_valid() || session.get_session() != XR_NULL_HANDLE) {
		dxr::wait_queue_idle(d3d_device, d3d_queue);
	}
	swapchain.destroy();
	window_layers.clear();
	window_layers.set_factory(nullptr);
	// Hands and controllers: their trackers and action spaces before the session.
	input.stop();
	session.shutdown();
	overlay.destroy();
	rig_in_subviewport = false; // a rig says it again when it starts
	rig_viewport = ObjectID();
	xr_subviewport = ObjectID();
	next_viewport_scan = 0;
	// The runtime DLL stays loaded (see dxr_runtime.h).

	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server) {
		if (rig_tracker.is_valid()) {
			xr_server->remove_tracker(rig_tracker);
		}
		if (initialized && xr_server->get_primary_interface().ptr() == this) {
			xr_server->set_primary_interface(Ref<XRInterface>());
		}
	}
	rig_tracker.unref();

	set_vsync_for_session(false);

	const bool was_initialized = initialized;
	const bool was_openxr_module = openxr_module;
	initialized = false;
	openxr_module = false;
	rd = nullptr;
	d3d_device = nullptr;
	d3d_queue = nullptr;
	render_size = Size2i(0, 0);
	render_scale_3d = 1.0f;
	render_exact_3d = false;
	failed_size = Size2i(0, 0);
	failed_views = 0;
	frame_views.clear();
	signalled_eye_tracking = false;
	plain_ui_checked = false;
	upscaler_replaced_logged = false;
	smaa_replaced_logged = false;
	window_placed = dxr::WINDOW_NOT_PLACED;
	stopped_since_ms = -1;
	mode_switch.reset();
	mode_switch_ticks_usec = 0;
	restored_usec = 0;
	minimized_seen = false;
	start_hold_frames = 0;
	mode_requested = -1;
	rig_tracker_name = StringName("head");
	queued_display_mode = -1;
	queued_eye_tracking_mode = -1;

	if (was_initialized) {
		if (!was_openxr_module) {
			dxr::log_info("submitted ", frames_submitted, " frame(s) with an image, ", frames_empty, " without.");
		}
		frames_submitted = 0;
		frames_empty = 0;
		// Back to a plain 2D view in the game window.
		SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
		Window *root = tree ? tree->get_root() : nullptr;
		if (root && root->is_using_xr()) {
			root->set_use_xr(false);
			// Godot sizes the window's viewport to the window again only at
			// its next size change; until then it keeps the views' count
			// (two in 3D) over one camera view and renders nothing.
			// Setting a content scale value (the same one) resizes it now.
			root->set_content_scale_mode(root->get_content_scale_mode());
			rebuild_render_target(root);
		}
		dxr::log_info("stopped.");
	}
}

void DisplayXRInterface::rebuild_render_target(Viewport *p_viewport) {
	const Ref<ViewportTexture> texture = p_viewport->get_texture();
	if (texture.is_null() || texture->get_width() <= 0 || texture->get_height() <= 0) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const RID viewport = p_viewport->get_viewport_rid();
	rs->viewport_set_size(viewport, 0, 0, 0);
	rs->viewport_set_size(viewport, texture->get_width(), texture->get_height(), 1);
}

#if defined(__linux__) && !defined(__ANDROID__)
// Under Wayland the window goes fullscreen once it is on the 3D display, not
// where it is: elsewhere it serves no 3D, and a fullscreen window on another
// monitor need not have the panel's shape, so for a few frames the runtime
// would get a window whose size is no scale of the one it presents at. Set
// when the runtime says where the panel is (each session), cleared once done.
static bool wayland_fullscreen_pending = false;

static void fullscreen_once_on_panel_wayland(const dxr::DisplayInfo &p_info) {
	const DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton();
	if (!ext || !ext->shows_in_wayland_window()) {
		wayland_fullscreen_pending = false;
		return;
	}
	if (ext->get_wayland_place(p_info) != DisplayXROpenXRExtension::WaylandPlace::ON_PANEL) {
		return;
	}
	wayland_fullscreen_pending = false;
	DisplayServer *ds = DisplayServer::get_singleton();
	const DisplayServer::WindowMode mode = ds->window_get_mode(0);
	if (mode != DisplayServer::WINDOW_MODE_FULLSCREEN && mode != DisplayServer::WINDOW_MODE_EXCLUSIVE_FULLSCREEN) {
		ds->window_set_mode(DisplayServer::WINDOW_MODE_FULLSCREEN, 0);
		dxr::log_info("the window is on the 3D display: it goes fullscreen.");
	}
}

// The 3D display's top-left in the compositor's coordinates, which Godot's
// screen positions are in under Wayland; the runtime's rect is in X11's. It is
// the one screen of the panel's pixel size; with two of them it is not known
// which.
static bool find_panel_wayland(const dxr::DisplayInfo &p_info, Vector2i &r_origin) {
	DisplayServer *ds = DisplayServer::get_singleton();
	const Vector2i size((int32_t)p_info.pixel_width, (int32_t)p_info.pixel_height);
	int found = 0;
	for (int i = 0; i < ds->get_screen_count(); i++) {
		if (ds->screen_get_size(i) == size) {
			r_origin = ds->screen_get_position(i);
			found++;
		}
	}
	return found == 1;
}

static void log_move_by_hand_wayland(const char *p_why) {
	dxr::log_info("a Wayland window cannot place itself (", p_why, "); move the window to the 3D display (in GNOME: Super+Shift+an arrow key)",
			wayland_fullscreen_pending ? ", where it goes fullscreen." : ".");
}

static void report_move_wayland() {
	const char *why = "";
	switch (dxr::take_wayland_window_move(why)) {
		case dxr::WaylandMove::MOVED:
			dxr::log_info("moved the window to the 3D display, through the runtime's GNOME Shell extension.");
			break;
		case dxr::WaylandMove::NOT_MOVED:
			dxr::log_info("the runtime's GNOME Shell extension did not move the window: ", why);
			log_move_by_hand_wayland("only GNOME Shell with that extension moves it");
			break;
		default:
			break;
	}
}
#endif

void DisplayXRInterface::place_window_on_display(const dxr::DisplayInfo &info, Rect2i &r_placed) {
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
	// Acted on once per desktop position: when the runtime first knows it, and
	// again if the panel moves (another monitor layout, a hotplug).
	const Rect2i where(info.desktop_left, info.desktop_top, info.desktop_width, info.desktop_height);
	if (!info.has_desktop_origin) {
		return;
	}
	if (where == r_placed) {
#if defined(__linux__) && !defined(__ANDROID__)
		report_move_wayland();
		if (wayland_fullscreen_pending) {
			fullscreen_once_on_panel_wayland(info);
		}
#endif
		return;
	}
#if defined(__linux__) && !defined(__ANDROID__)
	const DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton();
	const bool in_wayland_window = ext && ext->shows_in_wayland_window();
	if (in_wayland_window && ext->get_wayland_place(info) == DisplayXROpenXRExtension::WaylandPlace::UNKNOWN) {
		return; // asked again next frame
	}
	wayland_fullscreen_pending = false;
#endif
	r_placed = where;
	if (!get_setting_bool(SETTING_MOVE_TO_DISPLAY, true)) {
		return;
	}
	if (!info.panel_confirmed) {
		dxr::log_info("the runtime found no 3D panel on the desktop (it reports the main monitor); the window stays where it is.");
		return;
	}
	// Run from the editor, the game window sits inside the editor's Game tab
	// (Godot passes the tab's window with --wid). It cannot move or go
	// fullscreen there; it shows 3D where the editor window is.
	// OS.get_cmdline_args() leaves Godot's own options out, so the process
	// command line is read.
	if (!dxr::command_line_value("--wid").empty()) {
		dxr::log_info("the game runs inside the editor's Game tab; it shows 3D while that tab is on the 3D display.");
		return;
	}
	DisplayServer *ds = DisplayServer::get_singleton();
	// Godot moves the window by screen index, in its own coordinates (it also
	// keeps its fullscreen state that way). The screen holding the rect's
	// centre, or the origin when only that is known.
	const Vector2i panel = info.desktop_width > 0 && info.desktop_height > 0
			? Vector2i(info.desktop_left + info.desktop_width / 2, info.desktop_top + info.desktop_height / 2)
			: Vector2i(info.desktop_left, info.desktop_top);
#if defined(_WIN32)
	// The runtime's rect is in physical pixels, which Godot's own screen
	// positions are only when the process became per-monitor DPI aware. So
	// the monitor is found natively, per-monitor aware.
	const int screen = dxr::screen_at_desktop_point(panel.x, panel.y);
#elif defined(__APPLE__)
	// The runtime's rect is in CoreGraphics points from the main display's
	// top-left; Godot's screen positions are scaled to the largest screen
	// scale and start at the top-left of all screens. So the screen is found
	// natively.
	const int screen = dxr::screen_at_desktop_point(panel.x, panel.y);
#else
	// On X11 Godot's screen positions are the desktop's physical pixels, as
	// the runtime's rect is. Wayland does not let a window place itself: the
	// runtime's GNOME Shell extension moves it, or else the user (in GNOME,
	// Super+Shift+an arrow key moves a window to the next monitor). It goes
	// fullscreen once it is on the 3D display. Fullscreen, the 3D image covers
	// the panel 1:1.
	if (ds->get_name() != "X11") {
		// Only when the 3D image is in the game window: else the runtime's own
		// window shows it, and the game window stays as it is.
		if (!in_wayland_window) {
			return;
		}
		Vector2i origin;
		if (!find_panel_wayland(info, origin)) {
			// Nor is it clear then whether the window is there already.
			log_move_by_hand_wayland("which monitor is the 3D display is not clear");
			return;
		}
		wayland_fullscreen_pending = get_setting_bool(SETTING_FULLSCREEN, true);
		if (ext->get_wayland_place(info) != DisplayXROpenXRExtension::WaylandPlace::ON_PANEL) {
			dxr::request_wayland_window_move(origin.x, origin.y);
		}
		if (wayland_fullscreen_pending) {
			fullscreen_once_on_panel_wayland(info);
		}
		return;
	}
	int screen = -1;
	for (int i = 0; i < ds->get_screen_count(); i++) {
		if (Rect2i(ds->screen_get_position(i), ds->screen_get_size(i)).has_point(panel)) {
			screen = i;
			break;
		}
	}
#endif
	if (screen < 0 || screen >= ds->get_screen_count()) {
		dxr::log_warn("no screen at the 3D display's position (", panel, "); the window stays where it is.");
		return;
	}
	if (ds->window_get_current_screen(0) != screen) {
		ds->window_set_current_screen(screen, 0);
		dxr::log_info("moved the window to screen ", screen, " (the 3D display).");
	}
	if (get_setting_bool(SETTING_FULLSCREEN, true)) {
		const DisplayServer::WindowMode mode = ds->window_get_mode(0);
		if (mode != DisplayServer::WINDOW_MODE_FULLSCREEN && mode != DisplayServer::WINDOW_MODE_EXCLUSIVE_FULLSCREEN) {
			ds->window_set_mode(DisplayServer::WINDOW_MODE_FULLSCREEN, 0);
		}
	}
#endif
}

void DisplayXRInterface::update_render_target(bool p_force) {
	int32_t window_w = 0;
	int32_t window_h = 0;
	overlay.sync_to_parent(window_w, window_h);
	if (window_w <= 0 || window_h <= 0) {
		return; // Minimized.
	}

	// A 2x1 3D mode renders each eye at half width and half height; a 2D mode
	// renders view 0 alone, at the window size. Godot sizes the main
	// viewport, and so its 2D units, to the render target, and
	// XRInterfaceExtension has no render region. With keep_2d_size the target
	// stays at the window size in every mode and the 3D scene renders at the
	// view size through the root's 3D resolution scale (Godot scales it up
	// into the target, the runtime down into the view), so Controls keep
	// their size. Without it the target is the view size. A display zone
	// keeps the size either way: the zone's views are framed to the zone and
	// the runtime scales them into it.
	// A SubViewport that renders the views (a rig's, or a plain XRCamera3D's)
	// gets the target size, which the root's 3D scale does not reach: it gets
	// the view size. Until a viewport renders them, the rig that starts the
	// interface says where it is (it turns its viewport's XR on only once
	// the interface runs).
	const dxr::ViewLayout layout = session.layout_for_window(window_w, window_h);
	Size2i size(layout.width, layout.height);
	float scale_3d = 1.0f;
	bool exact_3d = false;
	const XrViewport xr_viewport = find_xr_viewport();
	if (keep_2d_size && (xr_viewport == XR_VIEWPORT_ROOT || (xr_viewport == XR_VIEWPORT_NONE && !rig_in_subviewport))) {
		// The larger axis ratio, so neither axis renders below the view (the
		// other is then rendered larger and scaled down), up to 1: a mode whose
		// view is larger than the window renders at the window's size, the
		// target's, and the runtime scales it up (rendering more would only be
		// scaled down into the target first). Godot truncates
		// target * scale to whole pixels, so half a pixel of the larger window
		// side more keeps an odd size from coming out one pixel short, while
		// neither axis gains more than half a pixel (a whole multiple stays
		// exact).
		const float half_pixel = 0.5f / (float)std::max(window_w, window_h);
		scale_3d = std::clamp(std::max((float)layout.width / (float)window_w, (float)layout.height / (float)window_h) + half_pixel, MIN_SCALE_3D, 1.0f);
		// The window a whole multiple of the view on both axes.
		exact_3d = window_w % layout.width == 0 && window_h % layout.height == 0 && window_w / layout.width == window_h / layout.height;
		size = Size2i(window_w, window_h);
	}
	const uint32_t views_wanted = layout.views;

	if (size == render_size && views_wanted == view_count && swapchain.is_valid()) {
		render_scale_3d = scale_3d;
		render_exact_3d = exact_3d;
		wanted_frames = 0;
		return;
	}
	if (size != wanted_size || views_wanted != wanted_views) {
		wanted_size = size;
		wanted_views = views_wanted;
		wanted_frames = 0;
	}
	if (!p_force && swapchain.is_valid() && ++wanted_frames < STABLE_FRAMES_BEFORE_RESIZE) {
		return;
	}
	wanted_frames = 0;
	if (size == failed_size && views_wanted == failed_views) {
		return; // refused before; tried again when the wanted size changes
	}
	if (recreate_swapchain((uint32_t)size.x, (uint32_t)size.y, views_wanted)) {
		render_scale_3d = scale_3d;
		render_exact_3d = exact_3d;
		failed_size = Size2i(0, 0);
		failed_views = 0;
	} else {
		failed_size = size;
		failed_views = views_wanted;
	}
}

namespace {

// Depth first and without allocations: a viewport under p_node (a
// SubViewport or a Window) that renders XR.
Viewport *find_xr_viewport_under(Node *p_node) {
	const int32_t count = p_node->get_child_count(true);
	for (int32_t i = 0; i < count; i++) {
		Node *child = p_node->get_child(i, true);
		Viewport *viewport = Object::cast_to<Viewport>(child);
		if (viewport && viewport->is_using_xr()) {
			return viewport;
		}
		if (Viewport *found = find_xr_viewport_under(child)) {
			return found;
		}
	}
	return nullptr;
}

} // namespace

DisplayXRInterface::XrViewport DisplayXRInterface::find_xr_viewport() {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	if (!root) {
		return XR_VIEWPORT_NONE;
	}
	if (root->is_using_xr()) {
		return XR_VIEWPORT_ROOT;
	}
	if (rig_viewport.is_valid()) {
		const Viewport *rig_vp = Object::cast_to<Viewport>(ObjectDB::get_instance((uint64_t)rig_viewport));
		if (rig_vp && rig_vp->is_inside_tree() && rig_vp->is_using_xr()) {
			return XR_VIEWPORT_SUB;
		}
	}
	if (xr_subviewport.is_valid()) {
		const Viewport *known = Object::cast_to<Viewport>(ObjectDB::get_instance((uint64_t)xr_subviewport));
		if (known && known->is_inside_tree() && known->is_using_xr()) {
			return XR_VIEWPORT_SUB;
		}
		xr_subviewport = ObjectID();
		next_viewport_scan = 0;
	}
	const uint64_t frame = Engine::get_singleton()->get_process_frames();
	if (frame < next_viewport_scan) {
		return XR_VIEWPORT_NONE;
	}
	next_viewport_scan = frame + VIEWPORT_SCAN_FRAMES;
	if (const Viewport *found = find_xr_viewport_under(root)) {
		xr_subviewport = ObjectID(found->get_instance_id());
		return XR_VIEWPORT_SUB;
	}
	return XR_VIEWPORT_NONE;
}

bool DisplayXRInterface::recreate_swapchain(uint32_t p_width, uint32_t p_height, uint32_t p_layers) {
	if (swapchain.is_valid()) {
		// Godot may still have frames in flight that write to the old images.
		dxr::wait_queue_idle(d3d_device, d3d_queue);
		swapchain.destroy();
	}
	if (!swapchain.create(session, rd, p_width, p_height, p_layers)) {
		render_size = Size2i(0, 0);
		return false;
	}
	render_size = Size2i((int)p_width, (int)p_height);
	view_count = p_layers;
	return true;
}

void DisplayXRInterface::handle_events() {
	events.clear();
	session.poll_events(events);
	for (const dxr::SessionEvent &e : events) {
		if (e.type == dxr::SessionEvent::MODE_CHANGED || e.type == dxr::SessionEvent::HARDWARE_STATE_CHANGED) {
			// The layout follows in update_render_target().
			session.refresh_display_info();
		}
	}
	emit_session_events(events);
}

void DisplayXRInterface::emit_session_events(const std::vector<dxr::SessionEvent> &p_events) {
	for (const dxr::SessionEvent &e : p_events) {
		switch (e.type) {
			case dxr::SessionEvent::SESSION_STARTED:
				stopped_since_ms = -1;
				set_vsync_for_session(true);
				apply_queued_requests();
				emit_signal("session_started");
				break;
			case dxr::SessionEvent::MODE_CHANGED:
				if (mode_requested == (e.value != 0 ? 1 : 0)) {
					mode_requested = -1;
				}
				// A mode from elsewhere (the runtime, another app): the factor
				// follows it in update_mode_switch().
				emit_signal("display_mode_changed", e.value != 0);
				break;
			case dxr::SessionEvent::MODE_REQUEST_DENIED:
				// A hidden window keeps the request: the runtime applies it
				// when the window is seen again.
				if (e.reason != DENIED_WINDOW_HIDDEN && mode_requested == e.value) {
					mode_requested = -1;
				}
				emit_signal("display_mode_request_denied", e.value != 0,
						e.reason >= DENIED_WORKSPACE_OWNS_MODE && e.reason <= DENIED_WINDOW_HIDDEN ? (ModeRequestDenial)e.reason : DENIED_UNKNOWN);
				break;
			case dxr::SessionEvent::HARDWARE_STATE_CHANGED:
				emit_signal("hardware_display_state_changed", e.value != 0);
				break;
			case dxr::SessionEvent::EYE_TRACKING_CHANGED:
				set_eye_tracking_signalled(e.value != 0);
				break;
			case dxr::SessionEvent::SESSION_STOPPED:
				// Nothing paces the loop without frames: vsync comes back.
				set_vsync_for_session(false);
				if (!openxr_module) {
					// Godot's OpenXR module runs its own session's lifecycle.
					stopped_since_ms = (int64_t)Time::get_singleton()->get_ticks_msec();
				}
				emit_signal("session_stopped");
				break;
			case dxr::SessionEvent::SESSION_LOST:
				emit_signal("session_lost");
				fall_back_to_2d("the session was lost");
				break;
			case dxr::SessionEvent::EXIT_REQUESTED: {
				dxr::log_info("the runtime asked the app to exit.");
				SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
				if (tree) {
					tree->quit();
				}
			} break;
		}
	}
}

void DisplayXRInterface::apply_queued_requests() {
	dxr::Session &s = active_session();
	if (queued_eye_tracking_mode >= 0) {
		s.request_eye_tracking_mode(queued_eye_tracking_mode == EYE_TRACKING_MANUAL);
		queued_eye_tracking_mode = -1;
	}
	if (queued_display_mode >= 0) {
		const bool want_3d = queued_display_mode == 1;
		queued_display_mode = -1;
		request_display_mode(want_3d);
	}
}

bool DisplayXRInterface::is_game_window_minimized() {
	DisplayServer *ds = DisplayServer::get_singleton();
	if (!ds) {
		return false;
	}
#if defined(__linux__) && !defined(__ANDROID__)
	// Under Wayland window_can_draw() is false one second after the last frame
	// callback, and the 3D image over the game window stops those: it says
	// nothing there. (Godot knows of a minimize only when the game minimized
	// itself: xdg-shell does not tell.)
	static const bool wayland = ds->get_name() == "Wayland";
	if (wayland) {
		return ds->window_get_mode(DisplayServer::MAIN_WINDOW_ID) == DisplayServer::WINDOW_MODE_MINIMIZED;
	}
#endif
	return !ds->window_can_draw(DisplayServer::MAIN_WINDOW_ID);
}

void DisplayXRInterface::update_mode_switch() {
	const uint64_t now = Time::get_singleton()->get_ticks_usec();
	const float delta = mode_switch_ticks_usec ? (float)((double)(now - mode_switch_ticks_usec) * 1.0e-6) : 0.0f;
	mode_switch_ticks_usec = now;
	// Minimized: the window cannot draw. Tracked on every frame, also during a
	// switch or while a request waits for the runtime (a request made while
	// minimized waits until the window shows again), so that a restore is
	// never missed.
	const bool minimized = is_game_window_minimized();
	if (minimized) {
		minimized_seen = true;
	} else if (minimized_seen) {
		minimized_seen = false;
		restored_usec = now;
	}
	if (start_hold_frames > 0 && is_session_running() && active_views().is_valid()) {
		start_hold_frames--;
		restored_usec = now;
	}
	if (restored_usec && now - restored_usec >= RESTORE_HOLD_USEC) {
		restored_usec = 0;
	}
	if (!mode_switch.is_active() && mode_requested < 0 && is_session_running()) {
		// Between switches the factor is the 3D in effect: 0 in 2D (one eye at
		// the canvas centre, as the switch to 2D leaves it), and while the
		// window is minimized (the runtime drops the lens and, unreported,
		// restores it on the next frame shown), 1 in 3D, eased in; after a
		// restore or a start over a 2D picture, once RESTORE_HOLD_USEC have
		// passed.
		if (!is_display_3d() || minimized || restored_usec || start_hold_frames > 0) {
			if (mode_switch.get_factor() != 0.0f) {
				mode_switch.snap(0.0f);
			}
		} else if (mode_switch.get_factor() < 1.0f) {
			mode_switch.request(true, true);
		}
	}
	if (!mode_switch.is_active()) {
		return;
	}
	bool fire = false;
	mode_switch.update(delta, fire);
	if (fire && is_session_running()) {
		const bool to_3d = mode_switch.get_target_3d();
		if (active_session().request_rendering_mode(to_3d)) {
			mode_requested = to_3d ? 1 : 0;
		}
	}
}

void DisplayXRInterface::fall_back_to_2d(const char *p_why) {
	dxr::log_warn(p_why, "; continuing in 2D.");
	// A rig with restart_on_focus starts it again (the own session only:
	// Godot's OpenXR module cannot start a lost session again).
	session_fell_back = !openxr_module;
	// Not from inside XRServer's process loop: at the end of the frame.
	callable_mp(this, &DisplayXRInterface::teardown).call_deferred();
}

void DisplayXRInterface::update_root_canvas(bool p_active) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	if (!root) {
		return;
	}
	// The size Godot gives the root this frame (Viewport::_check_xr_size runs
	// later in the frame): the primary interface's render target, which on
	// the own session update_render_target() has just set.
	const Ref<XRInterface> primary = XRServer::get_singleton()->get_primary_interface();
	const Vector2 units = primary.is_valid() ? primary->get_render_target_size() : root->get_visible_rect().size;
	const Vector2 pixels = Vector2(root->get_size());
	if (p_active && root->is_using_xr() && units.x > 0.0f && units.y > 0.0f && pixels.x > 0.0f && pixels.y > 0.0f) {
		if (!root_canvas_set) {
			root_canvas_saved = root->get_global_canvas_transform();
			root_canvas_set = true;
		}
		const Transform2D to_window = Transform2D().scaled(pixels / units);
		if (root->get_global_canvas_transform() != to_window) {
			root->set_global_canvas_transform(to_window);
		}
	} else if (root_canvas_set) {
		root_canvas_set = false;
		root->set_global_canvas_transform(root_canvas_saved);
	}
}

void DisplayXRInterface::update_root_3d(bool p_active) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	if (!root) {
		return;
	}
	// The game's own settings. The plugin never writes the root's properties:
	// it sets the rendering server's values only, so these stay the game's.
	const float game_scale = root->get_scaling_3d_scale();
	const Viewport::Scaling3DMode game_mode = root->get_scaling_3d_mode();
	const float game_bias = root->get_texture_mipmap_bias();
	const Viewport::ScreenSpaceAA game_aa = root->get_screen_space_aa();
	const bool root_xr = p_active && root->is_using_xr();

	Root3D wanted = { game_scale, game_mode, game_bias, game_aa };
	// keep_2d_size: the own session renders the 3D scene at the view size.
	if (root_xr && keep_2d_size && !openxr_module) {
		const float factor = render_scale_3d;
		wanted.scale = std::clamp(game_scale * factor, MIN_SCALE_3D, MAX_SCALE_3D);
		// Godot's default bilinear scaling, by a whole factor: nearest
		// instead. The runtime scales the target back down to the view, which
		// then gets the rendered pixels unchanged; bilinear both ways would
		// soften them.
		if (render_exact_3d && factor < 1.0f && game_scale == 1.0f && game_mode == Viewport::SCALING_3D_MODE_BILINEAR) {
			wanted.mode = Viewport::SCALING_3D_MODE_NEAREST;
		}
		// Godot samples textures log2(scale) mips finer below scale 1, for
		// upscalers that rebuild detail. Here the runtime scales the target
		// back down to the view, so the textures want the bias of the game's
		// own scale: Godot's extra for this one is taken back out.
		// (The difference first: exactly the game's bias at its own scale.)
		wanted.bias = game_bias + (std::log2(std::clamp(game_scale, MIN_SCALE_3D, 1.0f)) - std::log2(std::clamp(wanted.scale, MIN_SCALE_3D, 1.0f)));
	}
	// Godot 4.8's spatial upscalers (FSR 1, MetalFX spatial) and its SMAA
	// write each view to the render target's own texture, not to the XR
	// image: in stereo the views come out black on the own session and
	// cropped on the OpenXR module. The XR image is a texture array in every
	// display mode (the own session's 2D mode renders one view into it), and
	// FSR 1 takes no array: a 2D frame is black too. Bilinear and FXAA while
	// the main viewport renders into the XR image.
	if (root_xr && (game_mode == Viewport::SCALING_3D_MODE_FSR || game_mode == Viewport::SCALING_3D_MODE_METALFX_SPATIAL)) {
		wanted.mode = Viewport::SCALING_3D_MODE_BILINEAR;
		if (!upscaler_replaced_logged) {
			upscaler_replaced_logged = true;
			dxr::log_warn("Godot 4.8's ", game_mode == Viewport::SCALING_3D_MODE_FSR ? "FSR 1" : "MetalFX spatial",
					" scaling does not render into DisplayXR's views: bilinear while DisplayXR renders the main viewport.");
		}
	}
	if (root_xr && game_aa == Viewport::SCREEN_SPACE_AA_SMAA) {
		wanted.aa = Viewport::SCREEN_SPACE_AA_FXAA;
		if (!smaa_replaced_logged) {
			smaa_replaced_logged = true;
			dxr::log_warn("Godot 4.8's SMAA can leave DisplayXR's views black: FXAA while DisplayXR renders the main viewport.");
		}
	}

	const Root3D game = { game_scale, game_mode, game_bias, game_aa };
	const bool override = !(wanted == game);
	if (!override && !root_3d_overridden) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const RID viewport = root->get_viewport_rid();
	// The game's setters write the server when a value changes (the scale's
	// on every call), over the plugin's: those go back on top. Once the
	// override ends, the game's own values go back.
	const Root3D &to = override ? wanted : game;
	const bool first = override != root_3d_overridden;
	if (first || to.mode != root_3d_pushed.mode || game.mode != root_3d_game_seen.mode) {
		rs->viewport_set_scaling_3d_mode(viewport, (RenderingServer::ViewportScaling3DMode)to.mode);
	}
	// Every frame: the server skips an unchanged scale.
	rs->viewport_set_scaling_3d_scale(viewport, to.scale);
	if (first || to.bias != root_3d_pushed.bias || game.bias != root_3d_game_seen.bias) {
		rs->viewport_set_texture_mipmap_bias(viewport, to.bias);
	}
	if (first || to.aa != root_3d_pushed.aa || game.aa != root_3d_game_seen.aa) {
		rs->viewport_set_screen_space_aa(viewport, (RenderingServer::ViewportScreenSpaceAA)to.aa);
	}
	if (first || !(to == root_3d_pushed)) {
		root_3d_generation++; // get_display_info() reports it
	}
	root_3d_overridden = override;
	root_3d_pushed = to;
	root_3d_game_seen = game;
}

void DisplayXRInterface::update_window_layers_target(bool p_active) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	if (!p_active || !root || !root->is_using_xr()) {
		window_layers_target = RID();
		return;
	}
	if (!root_render_target.is_valid()) {
		root_render_target = RenderingServer::get_singleton()->viewport_get_render_target(root->get_viewport_rid());
	}
	window_layers_target = root_render_target;
}

void DisplayXRInterface::log_plain_ui() const {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	if (!root) {
		return;
	}
	// A rig's views in a SubViewportContainer are not UI (the rig hides the
	// container while they run). A node with a rig under it is not listed;
	// the items under it are, as if they were at the top.
	std::vector<const Node *> view_hosts;
	const TypedArray<Node> cameras = root->find_children("*", "XRCamera3D", true, false);
	for (int64_t i = 0; i < cameras.size(); i++) {
		const Node *camera = Object::cast_to<Node>(cameras[i]);
		for (const Node *up = camera ? camera->get_parent() : nullptr; up && up != root; up = up->get_parent()) {
			view_hosts.push_back(up);
		}
	}
	auto has_views = [&](const Node *p_node) {
		return std::find(view_hosts.begin(), view_hosts.end(), p_node) != view_hosts.end();
	};
	PackedStringArray hidden;
	const TypedArray<Node> layers = root->find_children("*", "CanvasLayer", true, false);
	for (int64_t i = 0; i < layers.size(); i++) {
		CanvasLayer *layer = Object::cast_to<CanvasLayer>(layers[i]);
		if (layer && layer->get_viewport() == root && layer->is_visible() && !layer->get_custom_viewport() && !Object::cast_to<DisplayXRWindowUI>(layer) && !has_views(layer)) {
			hidden.push_back(String("CanvasLayer ") + String(root->get_path_to(layer)));
		}
	}
	// Controls and Node2Ds (a HUD) on the root canvas: the top-level ones.
	const TypedArray<Node> items = root->find_children("*", "CanvasItem", true, false);
	for (int64_t i = 0; i < items.size(); i++) {
		CanvasItem *item = Object::cast_to<CanvasItem>(items[i]);
		if (!item || item->get_viewport() != root || !item->is_visible_in_tree() || item->get_canvas_layer_node() || has_views(item)) {
			continue;
		}
		const CanvasItem *parent = Object::cast_to<CanvasItem>(item->get_parent());
		if (!parent || has_views(parent)) {
			hidden.push_back(String(item->get_class()) + String(" ") + String(root->get_path_to(item)));
		}
	}
	if (!hidden.is_empty()) {
		dxr::log_warn("not shown while 3D runs (Godot draws no 2D into stereo views): ", String(", ").join(hidden),
				". UI over the 3D views goes in a DisplayXRWindowUI.");
	}
}

void DisplayXRInterface::_process() {
	if (!initialized) {
		return;
	}
	update_mode_switch();
	if (mode_switch.get_factor() != rig_factor) {
		apply_rig(); // also with no rig node, which sends its rig every frame
	}
	keep_wayland_vsync();
	if (openxr_module) {
		// Godot's OpenXR module runs the frame (the wrapper locates the views);
		// only pass the events on.
		events.clear();
		if (DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton()) {
			ext->take_events(events);
		}
		emit_session_events(events);
	} else {
		handle_events();
		session.poll_display_info();
		place_window_on_display(session.get_display_info(), window_placed);
		features.begin_frame();
		if (session.is_lost()) {
			frame_views.clear();
		} else {
			if (stopped_since_ms >= 0 && (int64_t)Time::get_singleton()->get_ticks_msec() - stopped_since_ms > STOPPED_FALLBACK_MS) {
				stopped_since_ms = -1;
				fall_back_to_2d("the runtime stopped the session and did not start it again");
			}
			update_render_target(false);
			dxr::LocatedFrame located;
			if (session.is_session_running() && session.wait_frame() && session.locate_views(rig, located, 0, &features)) {
				frame_views.set(located);
				// Hands and controllers, at the views' time and with their rig.
				input.update(session, rig);
			}
		}
	}
	// After the render target: input and Controls use this frame's size, and
	// the 3D scene renders at this frame's view size.
	update_root_canvas(true);
	update_root_3d(true);
	update_window_layers_target(true);
	// Once per session, at the first stereo frame (the own session draws 2D
	// in its 2D mode; Godot's OpenXR module always renders both views).
	if (!plain_ui_checked && (openxr_module || (view_count > 1 && swapchain.is_valid()))) {
		plain_ui_checked = true;
		log_plain_ui();
	}
	// A teardown above (session lost or stopped) is deferred, so this still
	// runs on a valid interface. The runtime's event and the located views
	// agree on the tracking state; whichever comes first signals it.
	set_eye_tracking_signalled(is_eye_tracking());
}

void DisplayXRInterface::set_eye_tracking_signalled(bool p_tracking) {
	if (p_tracking != signalled_eye_tracking) {
		signalled_eye_tracking = p_tracking;
		emit_signal("eye_tracking_changed", p_tracking, get_eye_tracking_mode());
	}
}

void DisplayXRInterface::_pre_render() {
	rendered = false;
	window_layers.begin_frame();
	if (!initialized || !session.is_frame_waited()) {
		return;
	}
	session.begin_frame();
}

bool DisplayXRInterface::_pre_draw_viewport(const RID &p_render_target) {
	if (!initialized || !session.is_frame_begun() || !session.should_render() || !frame_views.is_valid() || !swapchain.is_valid()) {
		return false;
	}
	return swapchain.acquire();
}

RID DisplayXRInterface::_get_color_texture() {
	return swapchain.get_current_texture();
}

void DisplayXRInterface::_trigger_haptic_pulse(const String &p_action_name, const StringName &p_tracker_name, double p_frequency, double p_amplitude, double p_duration_sec, double p_delay_sec) {
	// XRNode3D.trigger_haptic_pulse() lands here while this is the primary
	// interface (the plugin's own session). One haptic output per hand: the
	// action name does not matter; OpenXR has no delay.
	input.trigger_haptic_pulse(p_tracker_name, p_frequency, p_amplitude, p_duration_sec);
}

void DisplayXRInterface::_post_draw_viewport(const RID &p_render_target, const Rect2 &p_screen_rect) {
	// Nothing is blitted to Godot's own window: the overlay covers it and the
	// runtime presents the woven image there.
	if (!swapchain.is_acquired()) {
		return;
	}
	rendered = true;
	if (!is_window_layers_target(p_render_target)) {
		return;
	}
	// The window UI viewports were drawn before this one (Godot draws child
	// viewports first); copy them into their layers in this frame's commands.
	collect_window_layers(layer_sources);
	window_layers.render(layer_sources);
}

void DisplayXRInterface::_end_frame() {
	if (!initialized || !session.is_frame_begun()) {
		return;
	}
	// Godot has submitted this frame's GPU work to the queue the runtime
	// shares, so the image can be released now.
	const bool have_image = swapchain.is_acquired() && rendered;
	swapchain.release();
	window_layers.release();

	if (!have_image) {
		session.end_frame(nullptr, 0);
		frames_empty++;
		return;
	}

	// PRIMARY_STEREO takes exactly two views. In a one-view (2D) target the
	// second view repeats the first; the runtime uses view 0 there.
	XrCompositionLayerProjectionView proj_views[2] = { { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
		{ XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW } };
	for (uint32_t i = 0; i < 2; i++) {
		const uint32_t src = view_count > 1 ? i : 0;
		proj_views[i].pose = frame_views.view(src).pose;
		proj_views[i].fov = frame_views.view(src).fov;
		proj_views[i].subImage.swapchain = swapchain.get_handle();
		proj_views[i].subImage.imageRect.offset = { 0, 0 };
		proj_views[i].subImage.imageRect.extent = { (int32_t)swapchain.get_width(), (int32_t)swapchain.get_height() };
		proj_views[i].subImage.imageArrayIndex = src;
	}

	XrCompositionLayerProjection layer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
	layer.next = features.chain_projection_layer(nullptr);
	layer.space = session.get_space();
	layer.viewCount = 2;
	layer.views = proj_views;
	frame_layers.clear();
	frame_layers.push_back((const XrCompositionLayerBaseHeader *)&layer);
	frame_layers.insert(frame_layers.end(), window_layers.get_layers(), window_layers.get_layers() + window_layers.get_count());
	if (session.end_frame(frame_layers.data(), (uint32_t)frame_layers.size())) {
		frames_submitted++;
		if (frames_submitted == 2) {
			overlay.uncover(); // the runtime has had the first one to present
		}
		if (frames_submitted == 1) {
			dxr::log_info("first frame submitted (", render_size.x, " x ", render_size.y, ", ", (int64_t)view_count, " view(s)).");
		}
	}
}

Vector2 DisplayXRInterface::_get_render_target_size() {
	return Vector2(active_render_size());
}

uint32_t DisplayXRInterface::_get_view_count() {
	return active_view_count();
}

Transform3D DisplayXRInterface::_get_camera_transform() {
	// Only used by Godot for the reference frame; the camera node is the rig.
	return Transform3D();
}

TypedArray<Transform3D> DisplayXRInterface::_get_camera_offsets(const StringName &p_tracker_name) {
	// On the OpenXR module path Godot asks the OpenXR interface (the primary
	// one), which asks the wrapper; this answers direct calls the same way.
	if (!is_rig_tracker(p_tracker_name)) {
		return TypedArray<Transform3D>();
	}
	return active_views().offsets(active_view_count());
}

TypedArray<Projection> DisplayXRInterface::_get_camera_projections(const StringName &p_tracker_name, double p_aspect, double p_z_near, double p_z_far) {
	if (!is_rig_tracker(p_tracker_name)) {
		return TypedArray<Projection>();
	}
	return active_views().projections(active_view_count(), p_aspect, p_z_near, p_z_far);
}

Dictionary DisplayXRInterface::_get_system_info() const {
	Dictionary info;
	info["XRRuntimeName"] = "DisplayXR";
	info["XRRuntimeVersion"] = openxr_module ? String("Godot OpenXR module") : runtime.get_library_path();
	return info;
}

XRInterface::TrackingStatus DisplayXRInterface::_get_tracking_status() const {
	return is_eye_tracking() ? XRInterface::XR_NORMAL_TRACKING : XRInterface::XR_NOT_TRACKING;
}

PackedStringArray DisplayXRInterface::_get_suggested_tracker_names() const {
	PackedStringArray names;
	names.push_back(String(rig_tracker_name));
	return names;
}

const DisplayXROpenXRExtension *DisplayXRInterface::openxr_extension() const {
	return openxr_module ? DisplayXROpenXRExtension::get_singleton() : nullptr;
}

const dxr::Session &DisplayXRInterface::active_session() const {
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->get_session() : session;
}

dxr::Session &DisplayXRInterface::active_session() {
	DisplayXROpenXRExtension *ext = openxr_module ? DisplayXROpenXRExtension::get_singleton() : nullptr;
	return ext ? ext->get_session() : session;
}

const dxr::FrameViews &DisplayXRInterface::active_views() const {
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->get_views() : frame_views;
}

Size2i DisplayXRInterface::active_render_size() const {
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->get_render_size() : render_size;
}

void DisplayXRInterface::add_window_ui(DisplayXRWindowUI *p_ui) {
	if (std::find(window_uis.begin(), window_uis.end(), p_ui) == window_uis.end()) {
		window_uis.push_back(p_ui);
	}
}

void DisplayXRInterface::remove_window_ui(DisplayXRWindowUI *p_ui) {
	window_uis.erase(std::remove(window_uis.begin(), window_uis.end(), p_ui), window_uis.end());
}

bool DisplayXRInterface::are_window_layers_active() const {
	if (!initialized) {
		return false;
	}
	const DisplayXROpenXRExtension *ext = openxr_extension();
	return ext ? ext->can_draw_window_layers() : window_layers.has_factory();
}

void DisplayXRInterface::collect_window_layers(std::vector<dxr::WindowLayerSource> &r_sources) const {
	r_sources.clear();
	dxr::WindowLayerSource source;
	for (const DisplayXRWindowUI *ui : window_uis) {
		if (!ui->get_layer_source(source)) {
			continue;
		}
		// By canvas layer, bottom first; equal layers keep tree-entry order.
		auto at = r_sources.end();
		while (at != r_sources.begin() && (at - 1)->order > source.order) {
			--at;
		}
		r_sources.insert(at, source);
	}
}

void DisplayXRInterface::set_rig(const dxr::RigParams &p_rig) {
	rig_unscaled = p_rig;
	apply_rig();
}

void DisplayXRInterface::apply_rig() {
	// The smooth 2D/3D switch ramps the disparity, and the views' centre to
	// the canvas centre, where 2D frames them.
	rig_factor = mode_switch.get_factor();
	rig = rig_unscaled;
	rig.ipd_factor *= rig_factor;
	rig.parallax_factor *= rig_factor;
	if (DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton()) {
		ext->set_rig(rig);
	}
}

String DisplayXRInterface::get_plugin_version() {
	return String(DXR_PLUGIN_VERSION);
}

bool DisplayXRInterface::is_runtime_available() {
	if (DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton()) {
		// Godot's OpenXR module owns the runtime: DisplayXR runs only on its
		// session, so not where the wrapper turned that session down.
		return ext->is_active();
	}
	return dxr::Runtime::probe();
}

bool DisplayXRInterface::is_session_running() const {
	return initialized && active_session().is_session_running();
}

bool DisplayXRInterface::is_display_3d() const {
	// The 3D in effect. Without an active mode (a runtime without a mode
	// table, which switches the hardware only) it is the last switch's, so
	// request_display_mode() and update_mode_switch() see the same.
	const dxr::RenderingMode *m = active_session().get_active_mode();
	if (m) {
		return m->hardware_3d && m->view_count >= 2;
	}
	return is_session_running() && mode_switch.get_target_3d();
}

void DisplayXRInterface::call_when_running(const Callable &p_callable) {
	if (is_session_running()) {
		p_callable.call();
	} else if (!is_connected("session_started", p_callable)) {
		connect("session_started", p_callable, CONNECT_ONE_SHOT);
	}
}

bool DisplayXRInterface::request_display_mode(bool p_3d) {
	if (!is_session_running()) {
		// Applied when the session starts (session_started).
		queued_display_mode = p_3d ? 1 : 0;
		return true;
	}
	// The mode in effect, or already asked for and not reported yet.
	const bool current_3d = mode_requested >= 0 ? mode_requested == 1 : is_display_3d();
	if (!mode_switch.is_active() && current_3d == p_3d) {
		return true; // nothing to change, so no display_mode_changed
	}
	dxr::Session &s = active_session();
	bool sent = true;
	if (s.has_rendering_mode(p_3d)) {
		// The lens at once, as the Unity plugin does; the rendering mode when
		// the disparity allows (update_mode_switch).
		sent = s.request_hardware_mode(p_3d);
	}
	mode_switch.request(p_3d, current_3d);
	// A switch of no length fires now rather than a frame later.
	if (mode_switch.get_seconds() <= 0.0f) {
		update_mode_switch();
	}
	return sent;
}

bool DisplayXRInterface::shows_in_game_window() const {
	if (openxr_module) {
		const DisplayXROpenXRExtension *ext = DisplayXROpenXRExtension::get_singleton();
		return ext && ext->shows_in_game_window();
	}
	return overlay.exists();
}

Dictionary DisplayXRInterface::get_display_info() const {
	const dxr::Session &s = active_session();
	const Size2i size = active_render_size();
	// Rebuilt only when something it reports changed.
	const uint64_t key = ((uint64_t)s.get_info_generation() << 32) ^ ((uint64_t)(uint32_t)size.x << 16) ^ (uint64_t)(uint32_t)size.y ^
			((uint64_t)active_view_count() << 60) ^ (openxr_module ? 1ull << 63 : 0) ^ (initialized ? 1ull << 62 : 0) ^
			(shows_in_game_window() ? 1ull << 59 : 0);
	// A copy: a Dictionary is shared, and a script's changes must not reach
	// the cache.
	if (key == display_info_key && root_3d_generation == display_info_root_3d && !display_info_cache.is_empty()) {
		return display_info_cache.duplicate(true);
	}
	display_info_key = key;
	display_info_root_3d = root_3d_generation;

	const dxr::DisplayInfo &d = s.get_display_info();
	Dictionary info;
	info["valid"] = d.valid;
	info["size_meters"] = Vector2(d.width_m, d.height_m);
	info["size_pixels"] = Vector2i((int)d.pixel_width, (int)d.pixel_height);
	info["nominal_viewer"] = Vector3(d.nominal_viewer.x, d.nominal_viewer.y, d.nominal_viewer.z);
	info["recommended_view_scale"] = Vector2(d.recommended_scale_x, d.recommended_scale_y);
	if (d.has_desktop_origin) {
		info["desktop_position"] = Vector2i(d.desktop_left, d.desktop_top);
		info["panel_confirmed"] = d.panel_confirmed;
	}
	if (d.max_view_width > 0 && d.max_view_height > 0) {
		info["max_view_size"] = Vector2i((int)d.max_view_width, (int)d.max_view_height);
	}
	Array modes;
	for (const dxr::RenderingMode &m : s.get_modes()) {
		Dictionary md;
		md["index"] = (int64_t)m.index;
		md["name"] = m.name;
		md["view_count"] = (int64_t)m.view_count;
		md["tiles"] = Vector2i((int)m.tile_columns, (int)m.tile_rows);
		md["view_scale"] = Vector2(m.scale_x, m.scale_y);
		md["is_3d"] = m.hardware_3d;
		md["active"] = m.active;
		modes.push_back(md);
	}
	info["modes"] = modes;
	PackedStringArray eye_modes;
	if (d.eye_tracking_modes & XR_EYE_TRACKING_MODE_CAPABILITY_MANAGED_BIT_DXR) {
		eye_modes.push_back("managed");
	}
	if (d.eye_tracking_modes & XR_EYE_TRACKING_MODE_CAPABILITY_MANUAL_BIT_DXR) {
		eye_modes.push_back("manual");
	}
	info["eye_tracking_modes"] = eye_modes;
	if (d.eye_tracking_modes != 0) {
		info["default_eye_tracking_mode"] = d.manual_eye_tracking_by_default ? "manual" : "managed";
	}
	info["can_capture_atlas"] = s.can_capture_atlas();
	info["render_size"] = size;
	info["view_count"] = (int64_t)active_view_count();
	info["path"] = openxr_module ? "openxr_module" : "d3d12_direct";
	info["window"] = shows_in_game_window() ? "game" : "runtime";
	if (root_3d_overridden) {
		Dictionary render_3d;
		render_3d["scaling_3d_scale"] = root_3d_pushed.scale;
		render_3d["scaling_3d_mode"] = (int64_t)root_3d_pushed.mode;
		render_3d["texture_mipmap_bias"] = root_3d_pushed.bias;
		render_3d["screen_space_aa"] = (int64_t)root_3d_pushed.aa;
		info["render_3d"] = render_3d;
	}
	display_info_cache = info;
	return info.duplicate(true);
}

DisplayXRInterface::EyeTrackingMode DisplayXRInterface::get_eye_tracking_mode() const {
	if (queued_eye_tracking_mode >= 0) {
		return (EyeTrackingMode)queued_eye_tracking_mode;
	}
	return active_session().is_eye_tracking_manual() ? EYE_TRACKING_MANUAL : EYE_TRACKING_MANAGED;
}

bool DisplayXRInterface::request_eye_tracking_mode(EyeTrackingMode p_mode) {
	const dxr::DisplayInfo &d = active_session().get_display_info();
	const uint64_t wanted = p_mode == EYE_TRACKING_MANUAL ? XR_EYE_TRACKING_MODE_CAPABILITY_MANUAL_BIT_DXR : XR_EYE_TRACKING_MODE_CAPABILITY_MANAGED_BIT_DXR;
	if (initialized && d.valid && (d.eye_tracking_modes & wanted) == 0) {
		return false; // the display does not offer it
	}
	if (!is_session_running()) {
		queued_eye_tracking_mode = p_mode; // applied when the session starts
		return true;
	}
	return active_session().request_eye_tracking_mode(p_mode == EYE_TRACKING_MANUAL);
}

Vector3 DisplayXRInterface::get_viewer_position() const {
	const dxr::FrameViews &v = active_views();
	if (!v.is_valid()) {
		return Vector3();
	}
	const XrVector3f &l = v.view(0).pose.position;
	const XrVector3f &r = v.view(1).pose.position;
	return Vector3(l.x + r.x, l.y + r.y, l.z + r.z) * 0.5f;
}

Dictionary DisplayXRInterface::capture_atlas(const String &p_path_prefix, bool p_projection_only) {
	Dictionary result;
	if (!initialized) {
		return result;
	}
	// An absolute path the runtime can open (it runs in this process, but
	// does not know res:// or user://).
	String prefix = p_path_prefix.is_empty() ? default_atlas_prefix() : p_path_prefix;
	prefix = ProjectSettings::get_singleton()->globalize_path(prefix);
	dxr::AtlasCapture capture;
	if (prefix.is_empty() || !active_session().capture_atlas(prefix.utf8().get_data(), p_projection_only, capture)) {
		emit_signal("atlas_capture_failed", "the runtime cannot capture the atlas (no running session, or no XR_DXR_atlas_capture)");
		return result;
	}
	// The runtime writes it at its next frame, adding the layout to the name.
	const uint32_t tiles = capture.tile_columns * capture.tile_rows;
	const String path = prefix + "_atlas_" + String::num_int64(tiles) + "_" + String::num_int64(capture.tile_columns) + "x" + String::num_int64(capture.tile_rows) + ".png";
	result["path"] = path;
	result["path_prefix"] = prefix;
	result["atlas_size"] = Vector2i((int)capture.atlas_width, (int)capture.atlas_height);
	result["view_size"] = Vector2i((int)capture.view_width, (int)capture.view_height);
	result["tiles"] = Vector2i((int)capture.tile_columns, (int)capture.tile_rows);
	dxr::log_info("capturing the atlas to ", path, " at the next frame.");
	// As the Unity plugin: at once, before the runtime has written the file.
	emit_signal("atlas_saved", path);
	return result;
}

String DisplayXRInterface::default_atlas_prefix() const {
	// <Pictures>/DisplayXR/<name>-<N>; user://DisplayXR where there is no
	// pictures folder (Android).
	const std::string pictures = dxr::pictures_folder();
	const String folder = ProjectSettings::get_singleton()->globalize_path(
			pictures.empty() ? String("user://DisplayXR") : String::utf8(pictures.c_str()).path_join("DisplayXR"));
	if (!DirAccess::dir_exists_absolute(folder) && DirAccess::make_dir_recursive_absolute(folder) != OK) {
		dxr::log_warn("could not create ", folder, " for the atlas capture.");
		return String();
	}
	// The name: [A-Za-z0-9._-] only.
	String stem = String(dxr::get_setting("application/config/name", String()));
	for (int i = 0; i < stem.length(); i++) {
		const char32_t c = stem[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
			stem[i] = '_';
		}
	}
	if (stem.is_empty()) {
		stem = "DisplayXRApp";
	}
	// After the highest <stem>-<N>_atlas_* there, so captures accumulate.
	int64_t highest = 0;
	const String start = stem + "-";
	const PackedStringArray files = DirAccess::get_files_at(folder);
	for (const String &file : files) {
		const int atlas = file.find("_atlas_");
		if (file.begins_with(start) && atlas > start.length()) {
			const String number = file.substr(start.length(), atlas - start.length());
			if (number.is_valid_int()) {
				highest = MAX(highest, number.to_int());
			}
		}
	}
	return folder.path_join(stem + "-" + String::num_int64(highest + 1));
}
