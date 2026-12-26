// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_openxr.h"

#include "displayxr_interface.h"
#include "dxr_platform.h"
#include "dxr_wayland.h"

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/open_xrapi_extension.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/xr_server.hpp>

#include <algorithm>
#include <cmath>

using namespace godot;

namespace {

// Frames submitted to the covered child window before it shows, so that the
// runtime has presented a new one over the last frame from before the stop.
// None where the child is hidden meanwhile (show_covered() returns false): a
// runtime may present nothing to it.
constexpr int COVERED_FRAMES = 2;

#if defined(__linux__) && !defined(__ANDROID__)
// Frames until the sub-surface has the game window's size for the compositor
// too. Before the runtime presents into it, it is one pixel at the window's
// top left, which says nothing about the monitors the rest of it is on.
constexpr int WAYLAND_SETTLE_FRAMES = 10;
#endif

uint64_t as_handle(const void *p_pointer) {
	return (uint64_t)(uintptr_t)p_pointer;
}

Window *get_root_window() {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	return tree ? tree->get_root() : nullptr;
}

} // namespace

DisplayXROpenXRExtension *DisplayXROpenXRExtension::singleton = nullptr;

DisplayXROpenXRExtension::DisplayXROpenXRExtension() :
		rig_tracker(RIG_TRACKER) {
	singleton = this;
}

DisplayXROpenXRExtension::~DisplayXROpenXRExtension() {
	// Godot's OpenXR module frees its wrappers when it shuts down.
	overlay.destroy();
	session.shutdown();
	if (singleton == this) {
		singleton = nullptr;
	}
}

bool DisplayXROpenXRExtension::is_active() const {
	return session.get_session() != XR_NULL_HANDLE && !session.is_lost();
}

bool DisplayXROpenXRExtension::is_in_use() const {
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	return is_active() && xr && xr->is_initialized() && xr->is_openxr_module();
}

void DisplayXROpenXRExtension::interface_started() {
	[[maybe_unused]] const bool hide_pending = overlay_hide_frames > 0;
	overlay_hide_frames = 0;
	if (!is_active()) {
		return;
	}
	if (session.is_session_running()) {
#ifndef _WIN32
		if (hide_pending) {
			hide_overlay_now(); // stopped just now, and still shown
		}
#endif
		// The child window may hold a 3D frame from before the interface last
		// stopped, and the first new one takes a while (Godot rebuilds the
		// render target): until then the game's 2D image stays.
		covered_child_shown = overlay.show_covered();
		covered_frames = covered_child_shown ? COVERED_FRAMES : 0;
		overlay_covered = true;
		xr_viewport_drawn = false;
	} else {
		show_overlay();
	}
}

void DisplayXROpenXRExtension::show_overlay() {
	overlay.show();
#if defined(__linux__) && !defined(__ANDROID__)
	wayland_shown_frames = 0;
	set_wayland_lens(true);
#endif
}

void DisplayXROpenXRExtension::uncover_overlay() {
	overlay_covered = false;
	overlay.uncover();
#if defined(__linux__) && !defined(__ANDROID__)
	wayland_shown_frames = 0;
	set_wayland_lens(true);
#endif
}

void DisplayXROpenXRExtension::hold_game_window() {
#ifndef __ANDROID__
	// Godot mirrors the left view into the game window, and not over all of it
	// while a part of the render target is rendered (update_render_region()):
	// the rest is black. In front of a child window that has no new frame yet,
	// the mirror would flash up. Without a rect Godot presents no mirror, and
	// the game window keeps its last 2D image.
	Window *root = get_root_window();
	if (game_window_held || !root || !root->is_using_xr()) {
		return;
	}
	RenderingServer::get_singleton()->viewport_attach_to_screen(root->get_viewport_rid(), Rect2(), DisplayServer::MAIN_WINDOW_ID);
	game_window_held = true;
#endif
}

void DisplayXROpenXRExtension::release_game_window() {
	if (!game_window_held) {
		return;
	}
	game_window_held = false;
	if (Window *root = get_root_window()) {
		// Setting a content scale value (the same one) attaches the viewport
		// to the window with its rect again.
		root->set_content_scale_mode(root->get_content_scale_mode());
	}
}

void DisplayXROpenXRExtension::interface_stopped() {
	overlay_covered = false;
	release_game_window();
	features.stop_cursor();
	frame_views.clear();
	pending_events.clear();
	if (is_active() && session.is_session_running()) {
		// _on_process() counts the frames down.
		overlay_hide_frames = OVERLAY_HIDE_FRAMES;
	} else {
		hide_overlay_now();
	}
}

void DisplayXROpenXRExtension::hide_overlay_now() {
	overlay_hide_frames = 0;
	overlay_covered = false;
#if defined(__linux__) && !defined(__ANDROID__)
	const bool wayland_shown = overlay.is_wayland() && !overlay.is_wayland_hidden();
#endif
	overlay.hide();
#if defined(__linux__) && !defined(__ANDROID__)
	if (wayland_shown) {
		watch_wayland_hide();
		set_wayland_lens(false);
	}
#endif
}

void DisplayXROpenXRExtension::take_events(std::vector<dxr::SessionEvent> &r_events) {
	r_events.insert(r_events.end(), pending_events.begin(), pending_events.end());
	pending_events.clear();
}

Dictionary DisplayXROpenXRExtension::_get_requested_extensions(uint64_t p_xr_version) {
	// All optional: Godot sets each flag when the runtime has the extension.
	// Without them (another runtime), this wrapper stays out of the way.
	Dictionary request;
	request[XR_DXR_DISPLAY_INFO_EXTENSION_NAME] = as_handle(&ext_display_info);
	request[XR_DXR_VIEW_RIG_EXTENSION_NAME] = as_handle(&ext_view_rig);
	request[XR_DXR_ATLAS_CAPTURE_EXTENSION_NAME] = as_handle(&ext_atlas_capture);
	request[XR_DXR_CURSOR_DEPTH_EXTENSION_NAME] = as_handle(&ext_cursor_depth);
	request[XR_DXR_LOCAL_3D_ZONE_EXTENSION_NAME] = as_handle(&ext_local_3d_zone);
	request[XR_DXR_DISPLAY_ZONES_EXTENSION_NAME] = as_handle(&ext_display_zones);
#if defined(_WIN32)
	request[XR_DXR_WIN32_WINDOW_BINDING_EXTENSION_NAME] = as_handle(&ext_window_binding);
#elif defined(__linux__) && !defined(__ANDROID__)
	request[XR_DXR_XLIB_WINDOW_BINDING_EXTENSION_NAME] = as_handle(&ext_window_binding);
	// Only for a game that is going to run on Wayland (dxr_wayland.h): an X11
	// run's instance stays as it was.
	if (dxr::wayland_window_capture_wanted()) {
		request[XR_DXR_WAYLAND_SURFACE_BINDING_EXTENSION_NAME] = as_handle(&ext_wayland_binding);
	}
#elif defined(__APPLE__)
	request[XR_DXR_COCOA_WINDOW_BINDING_EXTENSION_NAME] = as_handle(&ext_window_binding);
#endif
	return request;
}

void DisplayXROpenXRExtension::_on_instance_created(uint64_t p_instance) {
#if defined(__linux__) && !defined(__ANDROID__)
	// Godot's OpenXR module makes its instance before Godot makes its
	// DisplayServer, with its Vulkan instance and its window: the window
	// capture layer goes on now (dxr_wayland.h), after the runtime made its
	// own Vulkan device inside xrCreateInstance.
	wayland_binding_spec = 0;
	if (!ext_wayland_binding) {
		return;
	}
	PFN_xrGetInstanceProcAddr gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(get_openxr_api()->get_instance_proc_addr("xrGetInstanceProcAddr"));
	wayland_binding_spec = dxr::Session::extension_version(gipa, XR_DXR_WAYLAND_SURFACE_BINDING_EXTENSION_NAME);
	if (wayland_binding_spec < WAYLAND_BINDING_MIN_SPEC) {
		dxr::log_warn("Wayland: the runtime has ", XR_DXR_WAYLAND_SURFACE_BINDING_EXTENSION_NAME, " spec ", (int64_t)wayland_binding_spec,
				", and the plugin needs spec ", (int64_t)WAYLAND_BINDING_MIN_SPEC, "; the runtime opens its own window.");
		return;
	}
	dxr::arm_wayland_window_capture();
#endif
}

void DisplayXROpenXRExtension::_on_instance_destroyed() {
#if defined(__linux__) && !defined(__ANDROID__)
	dxr::disarm_wayland_window_capture("the OpenXR instance is destroyed");
#endif
	openxr_interface.unref();
	overlay.destroy();
	session.shutdown();
	ext_display_info = false;
	ext_view_rig = false;
	ext_window_binding = false;
	ext_atlas_capture = false;
	ext_cursor_depth = false;
	ext_local_3d_zone = false;
	ext_display_zones = false;
#if defined(__linux__) && !defined(__ANDROID__)
	ext_wayland_binding = false;
	wayland_binding_spec = 0;
	set_wayland_geometry = nullptr;
#endif
}

uint64_t DisplayXROpenXRExtension::_set_session_create_and_get_next_pointer(void *p_next_pointer) {
#if defined(__linux__) && !defined(__ANDROID__)
	// The window capture layer goes off here at the latest (dxr_wayland.h),
	// also when DisplayXR stays off below.
	dxr::disarm_wayland_window_capture("the session is being created");
#endif
	if (!ext_display_info || !ext_view_rig) {
		dxr::log_info("Godot's OpenXR runtime is not DisplayXR (no ", XR_DXR_VIEW_RIG_EXTENSION_NAME, "); DisplayXR stays off.");
		return as_handle(p_next_pointer);
	}
	if (dxr::is_render_thread_separate()) {
		// The frame hooks run on the render thread there, while the rig and
		// the script API run on the main thread.
		dxr::log_error("DisplayXR does not support the separate render thread yet; set Rendering > Driver > Thread Model to Safe. DisplayXR stays off.");
		return as_handle(p_next_pointer);
	}

	Ref<OpenXRAPIExtension> api = get_openxr_api();
	PFN_xrGetInstanceProcAddr gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(api->get_instance_proc_addr("xrGetInstanceProcAddr"));
	if (!session.attach_instance(gipa, (XrInstance)api->get_instance(), (XrSystemId)api->get_system_id(), ext_atlas_capture)) {
		dxr::log_error("could not use Godot's OpenXR instance.");
		return as_handle(p_next_pointer);
	}
	// The cursor is used from spec 5 (the runtime draws), Local2D from spec 4.
	feature_extensions = DisplayXRFeatures::Extensions();
	const uint32_t cursor_spec = ext_cursor_depth ? dxr::Session::extension_version(gipa, XR_DXR_CURSOR_DEPTH_EXTENSION_NAME) : 0;
	feature_extensions.cursor_depth = cursor_spec >= dxr::CURSOR_DEPTH_DRAW_SPEC ? cursor_spec : 0;
	feature_extensions.local_3d_zone = ext_local_3d_zone &&
			dxr::Session::extension_version(gipa, XR_DXR_LOCAL_3D_ZONE_EXTENSION_NAME) >= DisplayXRFeatures::LOCAL_3D_ZONE_MIN_SPEC;
	feature_extensions.display_zones = ext_display_zones && feature_extensions.local_3d_zone ? dxr::Session::extension_version(gipa, XR_DXR_DISPLAY_ZONES_EXTENSION_NAME) : 0;

#if defined(__linux__) && !defined(__ANDROID__)
	// Under Wayland the game window comes from the window capture layer
	// (dxr_wayland.h), armed only with the binding at spec 2 or later.
	if (dxr::wayland_window_capture_armed() && ext_wayland_binding && wayland_binding_spec >= WAYLAND_BINDING_MIN_SPEC) {
		if (overlay.create_in_wayland_window()) {
			// Shown once DisplayXRInterface runs on the session, as the
			// child window is (below).
			overlay.hide();
			set_wayland_geometry = nullptr;
			gipa((XrInstance)api->get_instance(), "xrSetWaylandSurfaceGeometryDXR", reinterpret_cast<PFN_xrVoidFunction *>(&set_wayland_geometry));
			if (!set_wayland_geometry) {
				dxr::log_warn("Wayland: the runtime has no xrSetWaylandSurfaceGeometryDXR; the 3D image does not follow the window's size.");
			}
			wayland_geometry_failed = false;
			// The buffer size: the game window's in device pixels, so the
			// weave is 1:1 with the panel. The refresh, when the compositor
			// has said which output the sub-surface is on; else it follows.
			uint32_t width = 0;
			uint32_t height = 0;
			overlay.get_wayland_size(width, height);
			wayland_geometry = {};
			wayland_geometry.type = XR_TYPE_WAYLAND_SURFACE_GEOMETRY_DXR;
			wayland_geometry.next = p_next_pointer;
			wayland_geometry.width = width;
			wayland_geometry.height = height;
			wayland_geometry.refreshMilliHertz = overlay.get_wayland_refresh();
			wayland_refresh_sent = wayland_geometry.refreshMilliHertz;
			wayland_log_quiet = 0; // said once it holds
			wayland_binding = {};
			wayland_binding.type = XR_TYPE_WAYLAND_SURFACE_BINDING_CREATE_INFO_DXR;
			wayland_binding.next = &wayland_geometry;
			wayland_binding.wlDisplay = static_cast<wl_display *>(overlay.get_wl_display());
			wayland_binding.wlSurface = static_cast<wl_surface *>(overlay.get_wl_surface());
			wayland_binding.transparentBackgroundEnabled = XR_FALSE;
			return as_handle(&wayland_binding);
		}
	}
#endif
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
	if (ext_window_binding) {
#if defined(__APPLE__)
		// The editor's Game tab on macOS starts the game with --embedded: the
		// game draws into a layer the editor shows, with no window of its own.
		const bool has_window = !dxr::command_line_has("--embedded");
		if (!has_window) {
			dxr::log_warn("the editor's Game tab on macOS gives the game no window, so the runtime opens its own window. ",
					"To see 3D in the game window, pick \"Run the game in a floating window without the toolbar\" in the Game tab.");
		}
#else
		const bool has_window = true;
#endif
		// The runtime presents into a child of the game window, as on the
		// D3D12 path: Godot keeps presenting its own swapchain to the window.
		if (has_window && overlay.create_in_game_window()) {
			// Shown once DisplayXRInterface runs on the session
			// (interface_started()). If xrCreateSession fails, Godot calls no
			// wrapper hook and carries on in 2D, and the game's own image
			// must show.
			overlay.hide();
			window_binding = {};
#if defined(_WIN32)
			window_binding.type = XR_TYPE_WIN32_WINDOW_BINDING_CREATE_INFO_DXR;
			window_binding.windowHandle = overlay.get_hwnd();
#elif defined(__APPLE__)
			// The view is not the window's content view, so the runtime
			// leaves the window's drag and resize to AppKit.
			window_binding.type = XR_TYPE_COCOA_WINDOW_BINDING_CREATE_INFO_DXR;
			window_binding.viewHandle = overlay.get_ns_view();
#else
			window_binding.type = XR_TYPE_XLIB_WINDOW_BINDING_CREATE_INFO_DXR;
			window_binding.xDisplay = static_cast<Display *>(overlay.get_x11_display());
			window_binding.window = overlay.get_x11_window();
#endif
			window_binding.next = p_next_pointer;
			return as_handle(&window_binding);
		}
		if (has_window) {
			dxr::log_warn("could not make the child window; the runtime opens its own window.");
		}
	}
#endif
	return as_handle(p_next_pointer);
}

void DisplayXROpenXRExtension::_on_session_created(uint64_t p_session) {
#if defined(__linux__) && !defined(__ANDROID__)
	session_serial++;
	wayland_lens_off = false; // the last session's
#endif
	if (session.get_instance() == XR_NULL_HANDLE) {
		return;
	}
	// The child window stays until the instance goes, shown while the
	// session lives and DisplayXRInterface runs on it: the runtime presents
	// into it. Otherwise it stays hidden: Godot submits no layers, and a
	// shown child would cover the game's own image with an empty frame (or
	// the last 3D one).
	if (!session.attach_session((XrSession)p_session)) {
		session.shutdown();
		return;
	}
	// For the rig chained on Godot's own xrLocateViews, and the display zone
	// on its projection layer (Godot asks only registered wrappers).
	get_openxr_api()->register_frame_info_extension(this);
	get_openxr_api()->register_projection_layer_extension(this);
	window_placed = dxr::WINDOW_NOT_PLACED;
	frame_views.clear();
	if (is_in_use()) {
		show_overlay(); // a new session under a running interface
	}
	start_window_layers();
	features.attach(&session, &frame_views, feature_extensions);
}

void DisplayXROpenXRExtension::_on_session_destroyed() {
	// Godot calls this before xrDestroySession: the session and the window it
	// is bound to are still in use, so only this wrapper's state goes.
	stop_window_layers();
	features.detach(true);
	if (session.get_session() != XR_NULL_HANDLE) {
		get_openxr_api()->unregister_frame_info_extension(this);
		get_openxr_api()->unregister_projection_layer_extension(this);
	}
	session.destroy_session();
	pending_events.clear();
	openxr_interface.unref();
	frame_views.clear();
	render_size = Size2i(0, 0);
	// The game's own image shows again if Godot carries on without a session.
	hide_overlay_now();
#if defined(__linux__) && !defined(__ANDROID__)
	schedule_wayland_weave_drop();
#endif
}

#if defined(__linux__) && !defined(__ANDROID__)
void DisplayXROpenXRExtension::schedule_wayland_weave_drop() {
	// The runtime may present into the Wayland sub-surface until Godot
	// destroys the session, right after this hook; then nothing does, and its
	// hide (one pixel, at the runtime's next present: dxr_overlay_wayland.cpp)
	// may never land. The sub-surface goes after the next frame drawn, unless
	// a new session took it over meanwhile. At start-up or exit (no
	// RenderingServer), the next session or the instance's end destroys it.
	if (!overlay.is_wayland() || !Engine::get_singleton()->has_singleton("RenderingServer")) {
		return;
	}
	// The serial is a member, not a bound argument: a connection is matched
	// without its bound arguments, so one pending stands for any session.
	wayland_drop_serial = session_serial;
	RenderingServer *rs = RenderingServer::get_singleton();
	const Callable drop = callable_mp(this, &DisplayXROpenXRExtension::drop_wayland_weave);
	if (!rs->is_connected("frame_post_draw", drop)) {
		rs->connect("frame_post_draw", drop, Object::CONNECT_ONE_SHOT);
	}
}

void DisplayXROpenXRExtension::drop_wayland_weave() {
	if (wayland_drop_serial == session_serial && session.get_session() == XR_NULL_HANDLE && overlay.is_wayland()) {
		overlay.destroy();
	}
}

void DisplayXROpenXRExtension::watch_wayland_hide() {
	// The hide (one pixel) applies at the runtime's next present, which its
	// frame callback reports (dxr_overlay_wayland.cpp). Until then the last
	// frame still covers the game window, and Godot's V-Sync stays mailbox
	// (DisplayXRInterface::set_vsync_for_session()). Checked once per main
	// loop iteration, which runs whether Godot draws or not.
	//
	// Godot 4.8 keeps a lost session until the game exits. If its runtime
	// neither presents nor runs a frame (_on_process() runs only after its
	// xrWaitFrame succeeded) for WAYLAND_LOSS_UNMAP_USEC, it has stopped: the
	// sub-surface is unmapped, so its last frame does not stay over the game.
	// Not before: a covered or unmapped surface stalls a runtime that still
	// presents.
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	if (!tree) {
		return;
	}
	wayland_watch_since = Time::get_singleton()->get_ticks_usec();
	wayland_watch_serial = session_serial;
	wayland_watching = true;
	wayland_hide_since = wayland_watch_since;
	wayland_hide_committed = false;
	const Callable check = callable_mp(this, &DisplayXROpenXRExtension::check_wayland_hide);
	if (!tree->is_connected("process_frame", check)) {
		tree->connect("process_frame", check);
	}
}

void DisplayXROpenXRExtension::check_wayland_hide() {
	overlay.dispatch_wayland();
	const uint64_t now = Time::get_singleton()->get_ticks_usec();
	// Shown again, or gone (a new session, the drop).
	bool done = wayland_watch_serial != session_serial || !overlay.is_wayland_hidden() || !overlay.wayland_covers_window();
	if (!done && !session.is_lost() && !wayland_hide_committed && now - wayland_hide_since >= WAYLAND_HIDE_COMMIT_USEC) {
		wayland_hide_committed = true;
		overlay.commit_wayland_hide();
	}
	if (!done && session.is_lost()) {
		if (DisplayServer::get_singleton()->window_get_mode(0) == DisplayServer::WINDOW_MODE_MINIMIZED) {
			// No frame callbacks then. (Godot knows of a minimize only when
			// the game minimized itself: xdg-shell does not tell.)
			wayland_watch_since = now;
		} else if (now - wayland_watch_since >= WAYLAND_LOSS_UNMAP_USEC) {
			overlay.unmap_wayland();
			done = true;
		}
	}
	if (done) {
		wayland_watching = false;
		if (SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop())) {
			tree->disconnect("process_frame", callable_mp(this, &DisplayXROpenXRExtension::check_wayland_hide));
		}
		if (DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
			xr->restore_vsync_if_uncovered();
		}
	}
}

void DisplayXROpenXRExtension::set_wayland_lens(bool p_on) {
	// On Windows and X11 the runtime sees the child window go and turns the
	// lens off until it is back. It cannot see that the sub-surface shrank to
	// one pixel, and the game's 2D image would sit behind the 3D lens.
	const dxr::RenderingMode *mode = session.get_active_mode();
	if (p_on ? !wayland_lens_off : (!mode || !mode->hardware_3d)) {
		return; // not turned off here, or in a 2D mode anyway
	}
	if (!p_on) {
		wayland_lens_off = session.request_hardware_mode(false);
		return;
	}
	wayland_lens_off = false;
	if (mode && mode->hardware_3d) {
		session.request_hardware_mode(true);
	}
}
#endif

void DisplayXROpenXRExtension::start_window_layers() {
	// Window-space layers come with the window binding extension. Godot takes
	// layer providers only before the session runs; the graphics API is read
	// on the first frame (the RenderingServer singleton is not reachable from
	// an extension yet).
	bool window_bound = ext_window_binding;
#if defined(__linux__) && !defined(__ANDROID__)
	window_bound = window_bound || ext_wayland_binding;
#endif
	if (!window_bound) {
		return;
	}
	get_openxr_api()->register_composition_layer_provider(this);
	layer_provider = true;
	layer_format_picked = false;
}

void DisplayXROpenXRExtension::pick_window_layer_format() {
	layer_format_picked = true;
	const String driver = RenderingServer::get_singleton()->get_current_rendering_driver_name();
	dxr::GraphicsApi api;
	if (driver == "d3d12") {
		api = dxr::GraphicsApi::D3D12;
	} else if (driver == "vulkan") {
		api = dxr::GraphicsApi::VULKAN;
#ifdef _WIN32
	} else if (driver.begins_with("opengl")) {
		api = dxr::GraphicsApi::OPENGL; // the copy needs WGL
#endif
	} else if (driver == "metal") {
		api = dxr::GraphicsApi::METAL;
	} else {
		dxr::log_warn("window UI layers do not support the ", driver, " driver; DisplayXRWindowUI is not shown in 3D.");
		return;
	}
	layer_api = api;
	window_layers.set_factory([this, api](uint32_t p_width, uint32_t p_height) {
		return dxr::make_layer_swapchain(session, api, p_width, p_height);
	});
}

void DisplayXROpenXRExtension::stop_window_layers() {
	if (layer_provider) {
		get_openxr_api()->unregister_composition_layer_provider(this);
		layer_provider = false;
	}
	if (window_layers.has_factory()) {
		// Godot does not wait for the GPU before xrDestroySession: the last
		// frames' copies into the layer images may still run.
		dxr::wait_gpu_idle(layer_api);
	}
	window_layers.clear();
	window_layers.set_factory(nullptr);
}

void DisplayXROpenXRExtension::_on_pre_render() {
	// Normally released in _get_composition_layer_count(); this catches a
	// frame that drew the layers but never asked for them.
	window_layers.release();
	window_layers.begin_frame();
	if (overlay_covered) {
		hold_game_window(); // before Godot draws the viewports
	}
}

void DisplayXROpenXRExtension::_on_post_draw_viewport(const RID &p_render_target) {
	// Not the frame DisplayXR started in: Godot submits it with the views it
	// located before that, without the rig.
	xr_viewport_drawn = frame_views.is_valid() && !located_late;
	// Godot has drawn the window UI viewports before this one (child
	// viewports first); copy them into their layers in this frame's commands.
	if (!can_draw_window_layers()) {
		return;
	}
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (xr && !xr->is_window_layers_target(p_render_target)) {
		return;
	}
	if (xr) {
		xr->collect_window_layers(layer_sources);
	} else {
		layer_sources.clear();
	}
	// The images stay acquired until Godot has submitted this frame's GPU
	// work (the copies are only recorded here).
	window_layers.render(layer_sources);
}

int32_t DisplayXROpenXRExtension::_get_composition_layer_count() {
	// Godot asks after it submitted the frame (RenderingDevice::swap_buffers)
	// and before xrEndFrame, which needs the images released. It may ask more
	// than once a frame; release() is then a no-op.
	window_layers.release();
	if (overlay_covered && xr_viewport_drawn) {
		xr_viewport_drawn = false;
		if (covered_frames-- <= 0) {
			uncover_overlay();
		}
	}
	return is_in_use() ? (int32_t)window_layers.get_count() : 0;
}

uint64_t DisplayXROpenXRExtension::_get_composition_layer(int32_t p_index) {
	if (p_index < 0 || (uint32_t)p_index >= window_layers.get_count()) {
		return 0;
	}
	return as_handle(window_layers.get_layers()[p_index]);
}

int32_t DisplayXROpenXRExtension::_get_composition_layer_order(int32_t p_index) {
	return p_index + 1; // over Godot's projection layer (order 0), bottom first
}

uint64_t DisplayXROpenXRExtension::_set_view_locate_info_and_get_next_pointer(void *p_next_pointer) {
	// Godot locates its views (the ones it submits) with the same rig, so the
	// submitted poses and fovs match what the rig node renders with. A display
	// zone goes in front of the rig, as on the wrapper's own locate.
	if (!is_in_use() || !session.has_view_rig()) {
		return as_handle(p_next_pointer);
	}
	// Godot locates before the wrappers' _on_process: this frame's zone first.
	begin_features_frame();
	return as_handle(features.chain_godot_locate(session.build_rig_chain(rig, godot_locate_chain, p_next_pointer)));
}

void DisplayXROpenXRExtension::begin_features_frame() {
	const uint64_t frame = Engine::get_singleton()->get_process_frames();
	if (frame != features_frame) {
		features_frame = frame;
		features.begin_frame();
	}
}

uint64_t DisplayXROpenXRExtension::_set_projection_layer_and_get_next_pointer(void *p_next_pointer) {
	// The display zone binds Godot's projection layer to the zone's rect.
	if (!is_in_use()) {
		return as_handle(p_next_pointer);
	}
	return as_handle(features.chain_projection_layer(p_next_pointer));
}

void DisplayXROpenXRExtension::_on_state_ready() {
#if defined(__linux__) && !defined(__ANDROID__)
	// xrBeginSession (just called) turns the lens on for the 3D mode, also
	// when DisplayXR is stopped or not started yet (a 2D menu).
	if (overlay.is_wayland_hidden()) {
		set_wayland_lens(false);
	}
#endif
}

void DisplayXROpenXRExtension::_on_state_stopping() {
	// No frames from here: the runtime stops drawing the cursor, and a hide
	// that waits for frames happens now.
	features.stop_cursor();
	if (overlay_hide_frames > 0) {
		hide_overlay_now();
	}
}

void DisplayXROpenXRExtension::_on_state_loss_pending() {
	// Nor here, and _on_process() may not run again to count them.
	if (overlay_hide_frames > 0) {
		hide_overlay_now();
	}
}

bool DisplayXROpenXRExtension::_on_event_polled(const void *p_event) {
	if (session.get_instance() == XR_NULL_HANDLE || !p_event) {
		return false;
	}
	const XrEventDataBuffer &event = *reinterpret_cast<const XrEventDataBuffer *>(p_event);
	const size_t before = pending_events.size();
	const bool consumed = session.handle_event(event, pending_events);
	for (size_t i = before; i < pending_events.size(); i++) {
		const dxr::SessionEvent::Type t = pending_events[i].type;
		if (t == dxr::SessionEvent::MODE_CHANGED || t == dxr::SessionEvent::HARDWARE_STATE_CHANGED) {
			session.refresh_display_info();
		}
	}
	// Only the running interface reads them. Until it starts, the session
	// keeps its own state; queued, they would replay stale signals then.
	// Not is_in_use(): a loss (LOSS_PENDING, instance loss pending) has just
	// made the session inactive, and its SESSION_LOST must reach the
	// interface, which falls back to 2D on it.
	const DisplayXRInterface *xr = DisplayXRInterface::get_singleton();
	if (!xr || !xr->is_initialized() || !xr->is_openxr_module()) {
		pending_events.clear();
	}
	return consumed;
}

void DisplayXROpenXRExtension::_on_process() {
	if (!overlay_covered) {
		release_game_window(); // the child window shows over it
	}
#if defined(__linux__) && !defined(__ANDROID__)
	overlay.dispatch_wayland();
	if (wayland_watching) {
		wayland_watch_since = Time::get_singleton()->get_ticks_usec(); // the runtime still runs frames
	}
#endif
	// After xrWaitFrame: the predicted display time is this frame's.
#ifndef _WIN32
	// Where the covered child window is hidden (show_covered()), a runtime
	// that renders nothing for a hidden window would never bring the frame
	// that uncovers it.
	if (overlay_covered && !covered_child_shown && !get_openxr_api()->can_render()) {
		uncover_overlay();
	}
#endif
	if (overlay_hide_frames > 0 && --overlay_hide_frames == 0) {
		hide_overlay_now();
	}
	if (!is_active()) {
		frame_views.clear();
		return;
	}
	if (openxr_interface.is_null()) {
		// The servers are reachable from here on, not at session creation.
		openxr_interface = XRServer::get_singleton()->find_interface("OpenXR");
	}
	if (layer_provider && !layer_format_picked) {
		pick_window_layer_format();
	}
	if (!is_in_use()) {
		// Godot's session runs without DisplayXR on it (not started yet, or
		// stopped): no views, no window placement.
		frame_views.clear();
		return;
	}
	session.poll_display_info();
#if defined(__linux__) && !defined(__ANDROID__)
	if (!overlay.is_wayland() || overlay.is_wayland_hidden()) {
		wayland_shown_frames = 0;
	} else if (wayland_shown_frames < WAYLAND_SETTLE_FRAMES && get_openxr_api()->can_render()) {
		wayland_shown_frames++;
	}
#endif
	DisplayXRInterface::place_window_on_display(session.get_display_info(), window_placed);
	located_late = false;
	locate_frame();
}

void DisplayXROpenXRExtension::locate_late() {
	// Started after this frame's _on_process(). The rig's camera asks for its
	// views all the same, and would get a stand-in fov.
	if (is_in_use() && session.is_session_running() && !frame_views.is_valid()) {
		located_late = true;
		locate_frame();
	}
}

void DisplayXROpenXRExtension::locate_frame() {
	begin_features_frame();
	update_render_region();

	dxr::LocatedFrame located;
	features.set_locate_space((XrSpace)get_openxr_api()->get_play_space());
	if (session.locate_views(rig, located, (XrTime)get_openxr_api()->get_predicted_display_time(), &features)) {
		frame_views.set(located);
	}
}

void DisplayXROpenXRExtension::update_render_region() {
	int32_t window_w = 0;
	int32_t window_h = 0;
	overlay.sync_to_parent(window_w, window_h);
#if defined(__linux__) && !defined(__ANDROID__)
	update_wayland_geometry();
#endif
	if (window_w <= 0 || window_h <= 0) {
		return; // Minimized, or no child window (the runtime's own window).
	}

	// Godot's swapchain fits the largest view; only this region of it is
	// rendered and submitted. Godot renders both views in a one-view (2D) mode
	// too; the runtime shows the first.
	const dxr::ViewLayout layout = features.view_layout(session.layout_for_window(window_w, window_h));
	Size2i size(layout.width, layout.height);

	if (openxr_interface.is_valid()) {
		fit_swapchain(window_w, window_h);
		const Vector2 max_size = openxr_interface->get_recommended_target_size();
		if (max_size.x > 0 && max_size.y > 0) {
			size.x = std::min(size.x, (int)max_size.x);
			size.y = std::min(size.y, (int)max_size.y);
		}
	}
	if (size == render_size) {
		return;
	}
	if (render_size == Size2i(0, 0)) {
		dxr::log_info("rendering ", size.x, " x ", size.y, " per view (window ", window_w, " x ", window_h, ").");
	}
	render_size = size;
	get_openxr_api()->set_render_region(Rect2i(Point2i(0, 0), size));
}

#if defined(__linux__) && !defined(__ANDROID__)
DisplayXROpenXRExtension::WaylandPlace DisplayXROpenXRExtension::get_wayland_place(const dxr::DisplayInfo &p_info) const {
	uint32_t width = 0;
	uint32_t height = 0;
	const int outputs = overlay.get_wayland_outputs(width, height);
	if (outputs == 0 || width == 0 || height == 0 || p_info.pixel_width == 0 || p_info.pixel_height == 0) {
		return WaylandPlace::UNKNOWN;
	}
	if (outputs != 1 || width != p_info.pixel_width || height != p_info.pixel_height) {
		return WaylandPlace::ELSEWHERE;
	}
	return wayland_shown_frames >= WAYLAND_SETTLE_FRAMES ? WaylandPlace::ON_PANEL : WaylandPlace::UNKNOWN;
}

void DisplayXROpenXRExtension::update_wayland_geometry() {
	if (!overlay.is_wayland() || !set_wayland_geometry || wayland_geometry_failed) {
		return;
	}
	uint32_t width = 0;
	uint32_t height = 0;
	const bool resized = overlay.take_wayland_geometry(width, height);
	// The refresh of the output the window is on: the runtime cannot read it
	// under Wayland, and keeps 60 Hz without it. 0 (not known) is not sent.
	const uint32_t refresh = overlay.get_wayland_refresh();
	if (!resized && (refresh == 0 || refresh == wayland_refresh_sent)) {
		if (wayland_log_quiet >= 0 && ++wayland_log_quiet >= WAYLAND_LOG_QUIET_FRAMES) {
			wayland_log_quiet = -1;
			overlay.get_wayland_size(width, height);
			dxr::log_info("Wayland: the runtime presents at ", (int64_t)width, "x", (int64_t)height, " px",
					wayland_refresh_sent ? ", " : "", wayland_refresh_sent ? String::num(wayland_refresh_sent / 1000.0, 3) + " Hz" : String(), ".");
		}
		return;
	}
	if (!resized) {
		overlay.get_wayland_size(width, height);
	}
	if (width == 0 || height == 0) {
		return;
	}
	const XrResult result = set_wayland_geometry(session.get_session(), width, height, refresh);
	if (XR_FAILED(result)) {
		wayland_geometry_failed = true;
		dxr::log_warn("Wayland: the runtime did not take the game window's size (", (int64_t)result, "); the 3D image may not fit the window.");
		return;
	}
	if (refresh) {
		wayland_refresh_sent = refresh;
	}
	wayland_log_quiet = 0;
}
#endif

void DisplayXROpenXRExtension::fit_swapchain(int32_t p_window_w, int32_t p_window_h) {
	// Godot sizes its swapchain from the runtime's recommended view size,
	// which fits the 3D modes; a 2D view is the whole window. The runtime
	// states the largest view any mode of any screen needs
	// (XrDisplayRenderingWorstCaseDXR), so the swapchain gets that size before
	// Godot first makes it, and never grows. Without it (an older runtime),
	// the swapchain grows to the window x the largest view scale.
	const double multiplier = openxr_interface->get_render_target_size_multiplier();
	const Vector2 current = openxr_interface->get_recommended_target_size();
	if (multiplier <= 0.0 || current.x <= 0 || current.y <= 0) {
		return;
	}
	const dxr::DisplayInfo &info = session.get_display_info();
	Vector2 need;
	if (info.max_view_width > 0 && info.max_view_height > 0) {
		need = Vector2((real_t)info.max_view_width, (real_t)info.max_view_height);
	} else {
		float max_scale_x = 0.0f;
		float max_scale_y = 0.0f;
		session.get_max_view_scale(max_scale_x, max_scale_y);
		need = Vector2(p_window_w * max_scale_x, p_window_h * max_scale_y);
	}
	const Vector2 recommended = current / multiplier;
	const double wanted = std::max(need.x / recommended.x, need.y / recommended.y);
	if (wanted <= multiplier + 0.001) {
		return;
	}
	const double rounded = std::ceil(wanted * 100.0) / 100.0;
	openxr_interface->set_render_target_size_multiplier(rounded);
	dxr::log_info("swapchain ", (int64_t)std::lround(recommended.x * rounded), " x ", (int64_t)std::lround(recommended.y * rounded),
			" per view (Godot's OpenXR render target multiplier ", rounded, "), so a 2D view is full size.");
}

TypedArray<Transform3D> DisplayXROpenXRExtension::_get_camera_offsets(const StringName &p_tracker_name) {
	// Godot asks every wrapper about every tracker other than "head".
	if (p_tracker_name != rig_tracker) {
		return TypedArray<Transform3D>();
	}
	locate_late();
	return frame_views.offsets(2);
}

TypedArray<Projection> DisplayXROpenXRExtension::_get_camera_projections(const StringName &p_tracker_name, double p_aspect, double p_z_near, double p_z_far) {
	if (p_tracker_name != rig_tracker) {
		return TypedArray<Projection>();
	}
	locate_late();
	return frame_views.projections(2, p_aspect, p_z_near, p_z_far);
}
