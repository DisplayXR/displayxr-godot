// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_interface.h"

#include "dxr_platform.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/xr_server.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/math.hpp>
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

// Render target changes (window resize, 2D/3D switch) take effect once the
// wanted size has been stable this many frames, so a window drag does not
// rebuild the swapchain every frame.
constexpr int STABLE_FRAMES_BEFORE_RESIZE = 3;
// While the display size is unknown, ask the runtime again about once a second.
constexpr int DISPLAY_INFO_POLL_FRAMES = 60;

// After STOPPING the runtime normally answers xrEndSession with READY (the
// session goes on) or EXITING (the app quits) at once. A session that stays
// stopped this long leaves the child window over a game that renders nothing,
// so the game goes back to 2D.
constexpr int64_t STOPPED_FALLBACK_MS = 3000;

bool get_setting_bool(const char *p_name, bool p_default) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps || !ps->has_setting(p_name)) {
		return p_default;
	}
	return (bool)ps->get_setting(p_name);
}

void add_bool_setting(const char *p_name, bool p_default) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return;
	}
	if (!ps->has_setting(p_name)) {
		ps->set_setting(p_name, p_default);
	}
	ps->set_initial_value(p_name, p_default);
	ps->set_as_basic(p_name, true);
	Dictionary info;
	info["name"] = p_name;
	info["type"] = Variant::BOOL;
	ps->add_property_info(info);
}

Transform3D to_transform(const XrPosef &p_pose) {
	const Quaternion q(p_pose.orientation.x, p_pose.orientation.y, p_pose.orientation.z, p_pose.orientation.w);
	return Transform3D(Basis(q.normalized()), Vector3(p_pose.position.x, p_pose.position.y, p_pose.position.z));
}

Projection to_projection(const XrFovf &p_fov, double p_near, double p_far) {
	const double l = std::tan(p_fov.angleLeft) * p_near;
	const double r = std::tan(p_fov.angleRight) * p_near;
	const double b = std::tan(p_fov.angleDown) * p_near;
	const double t = std::tan(p_fov.angleUp) * p_near;
	return Projection::create_frustum(l, r, b, t, p_near, p_far);
}

} // namespace

DisplayXRInterface *DisplayXRInterface::singleton = nullptr;

DisplayXRInterface::DisplayXRInterface() {
	singleton = this;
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
	ClassDB::bind_method(D_METHOD("is_display_3d"), &DisplayXRInterface::is_display_3d);
	ClassDB::bind_method(D_METHOD("request_display_mode", "mode_3d"), &DisplayXRInterface::request_display_mode);
	ClassDB::bind_method(D_METHOD("get_display_info"), &DisplayXRInterface::get_display_info);
	ClassDB::bind_method(D_METHOD("is_eye_tracking"), &DisplayXRInterface::is_eye_tracking);
	ClassDB::bind_method(D_METHOD("is_session_running"), &DisplayXRInterface::is_session_running);

	ADD_SIGNAL(MethodInfo("display_mode_changed", PropertyInfo(Variant::BOOL, "is_3d")));
	ADD_SIGNAL(MethodInfo("display_mode_request_denied", PropertyInfo(Variant::INT, "requested_3d"), PropertyInfo(Variant::INT, "reason")));
	ADD_SIGNAL(MethodInfo("session_stopped"));
	ADD_SIGNAL(MethodInfo("session_lost"));
}

void DisplayXRInterface::register_project_settings() {
	add_bool_setting(SETTING_MOVE_TO_DISPLAY, true);
	add_bool_setting(SETTING_FULLSCREEN, true);
	add_bool_setting(SETTING_DISABLE_VSYNC, true);
	add_bool_setting(SETTING_PER_MONITOR_DPI, true);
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
		dxr::log_error("needs the Forward+ or Mobile renderer (the Compatibility renderer has no RenderingDevice).");
		return false;
	}
	const String driver = rs->get_current_rendering_driver_name();
	if (driver != "d3d12") {
		dxr::log_error("needs the Direct3D 12 driver, but Godot runs on '", driver,
				"'. Set Project Settings > Rendering > Rendering Device > Driver (Windows) to d3d12.");
		return false;
	}
	// _process runs on the main thread, _pre_render and _end_frame on the
	// render thread: with a separate one they would race.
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
	if (Engine::get_singleton()->is_editor_hint()) {
		dxr::log_info("not started in the editor; run the project to see 3D.");
		return false;
	}
	if (!check_renderer()) {
		return false;
	}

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

	String app_name;
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps && ps->has_setting("application/config/name")) {
		app_name = ps->get_setting("application/config/name");
	}
	if (!session.init_instance(runtime, app_name)) {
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

	place_window_on_display();

	DisplayServer *ds = DisplayServer::get_singleton();
	void *game_hwnd = (void *)ds->window_get_native_handle(DisplayServer::WINDOW_HANDLE, 0);
	if (!overlay.create(game_hwnd)) {
		teardown();
		return false;
	}

#ifdef _WIN32
	if (!session.create_session_d3d12(d3d_device, d3d_queue, overlay.get_hwnd())) {
		teardown();
		return false;
	}
#endif

	// XRCamera3D only asks the interface for its views while a tracker with
	// its name exists. No pose is ever set, so the camera stays where the
	// scene puts it.
	head_tracker.instantiate();
	head_tracker->set_tracker_type(XRServer::TRACKER_HEAD);
	head_tracker->set_tracker_name("head");
	XRServer::get_singleton()->add_tracker(head_tracker);

	initialized = true;
	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server->get_primary_interface().ptr() != this) {
		xr_server->set_primary_interface(Ref<XRInterface>(this));
	}

	update_render_target(true);
	dxr::log_info("started.");
	return true;
}

void DisplayXRInterface::set_vsync_for_session(bool p_running) {
	// While the session runs, xrWaitFrame paces the loop and Godot's own vsync
	// on top would halve it. Otherwise nothing paces it: vsync comes back.
	DisplayServer *ds = DisplayServer::get_singleton();
	if (!ds) {
		return;
	}
	if (p_running && !vsync_changed && get_setting_bool(SETTING_DISABLE_VSYNC, true)) {
		previous_vsync = ds->window_get_vsync_mode(0);
		if (previous_vsync != DisplayServer::VSYNC_DISABLED) {
			ds->window_set_vsync_mode(DisplayServer::VSYNC_DISABLED, 0);
			vsync_changed = true;
		}
	} else if (!p_running && vsync_changed) {
		ds->window_set_vsync_mode(previous_vsync, 0);
		vsync_changed = false;
	}
}

void DisplayXRInterface::_uninitialize() {
	teardown();
}

void DisplayXRInterface::teardown() {
	if (swapchain.is_valid() || session.get_session() != XR_NULL_HANDLE) {
		dxr::wait_queue_idle(d3d_device, d3d_queue);
	}
	swapchain.destroy();
	session.shutdown();
	overlay.destroy();
	// The runtime DLL stays loaded (see dxr_runtime.h).

	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server) {
		if (head_tracker.is_valid()) {
			xr_server->remove_tracker(head_tracker);
		}
		if (initialized && xr_server->get_primary_interface().ptr() == this) {
			xr_server->set_primary_interface(Ref<XRInterface>());
		}
	}
	head_tracker.unref();

	set_vsync_for_session(false);

	const bool was_initialized = initialized;
	initialized = false;
	rd = nullptr;
	d3d_device = nullptr;
	d3d_queue = nullptr;
	render_size = Size2i(0, 0);
	have_views = false;
	stopped_since_ms = -1;
	window_placed = NOT_PLACED;

	if (was_initialized) {
		dxr::log_info("submitted ", frames_submitted, " frame(s) with an image, ", frames_empty, " without.");
		frames_submitted = 0;
		frames_empty = 0;
		// Back to a plain 2D view in the game window.
		SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
		if (tree && tree->get_root()) {
			tree->get_root()->set_use_xr(false);
		}
		dxr::log_info("stopped.");
	}
}

void DisplayXRInterface::place_window_on_display() {
#ifdef _WIN32
	// Acted on once per desktop position: when the runtime first knows it
	// (the display info can arrive after the session started), and again if
	// the panel moves (another monitor layout, a hotplug).
	const dxr::DisplayInfo &info = session.get_display_info();
	const Rect2i where(info.desktop_left, info.desktop_top, info.desktop_width, info.desktop_height);
	if (!info.has_desktop_origin || where == window_placed) {
		return;
	}
	window_placed = where;
	if (!get_setting_bool(SETTING_MOVE_TO_DISPLAY, true)) {
		return;
	}
	// Run from the editor, the game window sits inside the editor's Game tab
	// (Godot passes the tab's window with --wid). It cannot move or go
	// fullscreen there; it shows 3D where the editor window is.
	if (!dxr::command_line_value("--wid").empty()) {
		dxr::log_info("the game runs inside the editor's Game tab; it shows 3D while that tab is on the 3D display.");
		return;
	}
	DisplayServer *ds = DisplayServer::get_singleton();
	// The runtime's rect is in physical pixels, which Godot's own screen
	// positions are only when the process became per-monitor DPI aware. So
	// the monitor is found natively, per-monitor aware, and Godot moves the
	// window by screen index, in its own coordinates (it also keeps its
	// fullscreen state that way). The rect's centre, or the origin when only
	// that is known.
	const Vector2i panel = info.desktop_width > 0 && info.desktop_height > 0
			? Vector2i(info.desktop_left + info.desktop_width / 2, info.desktop_top + info.desktop_height / 2)
			: Vector2i(info.desktop_left, info.desktop_top);
	const int screen = dxr::screen_at_desktop_point(panel.x, panel.y);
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

	// Per-view size = window client size x the active mode's view scale
	// (a 2x1 3D mode renders each eye at half width and half height).
	float scale_x = session.get_display_info().recommended_scale_x;
	float scale_y = session.get_display_info().recommended_scale_y;
	uint32_t views_wanted = 2;
	if (const dxr::RenderingMode *mode = session.get_active_mode()) {
		scale_x = mode->scale_x;
		scale_y = mode->scale_y;
		// A one-tile mode (2D) shows only view 0: render it alone.
		views_wanted = (mode->tile_columns * mode->tile_rows) > 1 ? 2 : 1;
	}
	const Size2i size(std::max(1, (int)std::lround(window_w * scale_x)), std::max(1, (int)std::lround(window_h * scale_y)));

	if (size == render_size && views_wanted == view_count && swapchain.is_valid()) {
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
	recreate_swapchain((uint32_t)size.x, (uint32_t)size.y, views_wanted);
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
	std::vector<dxr::SessionEvent> events;
	session.poll_events(events);
	for (const dxr::SessionEvent &e : events) {
		switch (e.type) {
			case dxr::SessionEvent::SESSION_STARTED:
				stopped_since_ms = -1;
				set_vsync_for_session(true);
				break;
			case dxr::SessionEvent::MODE_CHANGED:
				// The layout follows in update_render_target().
				session.refresh_display_info();
				emit_signal("display_mode_changed", e.value != 0);
				break;
			case dxr::SessionEvent::MODE_REQUEST_DENIED:
				emit_signal("display_mode_request_denied", e.value, e.reason);
				break;
			case dxr::SessionEvent::HARDWARE_STATE_CHANGED:
				session.refresh_display_info();
				break;
			case dxr::SessionEvent::SESSION_STOPPED:
				// Nothing paces the loop without frames: vsync comes back.
				set_vsync_for_session(false);
				stopped_since_ms = (int64_t)Time::get_singleton()->get_ticks_msec();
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

void DisplayXRInterface::fall_back_to_2d(const char *p_why) {
	dxr::log_warn(p_why, "; continuing in 2D.");
	// Not from inside XRServer's process loop: at the end of the frame.
	callable_mp(this, &DisplayXRInterface::teardown).call_deferred();
}

void DisplayXRInterface::_process() {
	if (!initialized) {
		return;
	}
	handle_events();
	if (!session.get_display_info().valid && ++display_info_poll_frames >= DISPLAY_INFO_POLL_FRAMES) {
		display_info_poll_frames = 0;
		session.refresh_display_info();
	}
	place_window_on_display();
	if (session.is_lost()) {
		have_views = false;
		return;
	}
	if (stopped_since_ms >= 0 && (int64_t)Time::get_singleton()->get_ticks_msec() - stopped_since_ms > STOPPED_FALLBACK_MS) {
		stopped_since_ms = -1;
		fall_back_to_2d("the runtime stopped the session and did not start it again");
	}
	update_render_target(false);
	if (!session.is_session_running()) {
		return;
	}
	if (!session.wait_frame()) {
		return;
	}
	bool tracking = false;
	if (session.locate_views(rig, views, tracking)) {
		if (!have_views || frames_submitted == 120) {
			for (int i = 0; i < 2; i++) {
				const XrPosef &p = views[i].pose;
				const XrFovf &f = views[i].fov;
				dxr::log_info("view ", i, ": eye (", p.position.x, ", ", p.position.y, ", ", p.position.z, "), fov L/R/U/D ",
						Math::rad_to_deg(f.angleLeft), " / ", Math::rad_to_deg(f.angleRight), " / ",
						Math::rad_to_deg(f.angleUp), " / ", Math::rad_to_deg(f.angleDown), " deg",
						tracking ? " (eye tracked)" : "");
			}
		}
		have_views = true;
		eye_tracking = tracking;
	}
}

void DisplayXRInterface::_pre_render() {
	rendered = false;
	if (!initialized || !session.is_frame_waited()) {
		return;
	}
	session.begin_frame();
}

bool DisplayXRInterface::_pre_draw_viewport(const RID &p_render_target) {
	if (!initialized || !session.is_frame_begun() || !session.should_render() || !have_views || !swapchain.is_valid()) {
		return false;
	}
	return swapchain.acquire();
}

RID DisplayXRInterface::_get_color_texture() {
	return swapchain.get_current_texture();
}

void DisplayXRInterface::_post_draw_viewport(const RID &p_render_target, const Rect2 &p_screen_rect) {
	// Nothing is blitted to Godot's own window: the overlay covers it and the
	// runtime presents the woven image there.
	if (swapchain.is_acquired()) {
		rendered = true;
	}
}

void DisplayXRInterface::_end_frame() {
	if (!initialized || !session.is_frame_begun()) {
		return;
	}
	// Godot has submitted this frame's GPU work to the queue the runtime
	// shares, so the image can be released now.
	const bool have_image = swapchain.is_acquired() && rendered;
	swapchain.release();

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
		proj_views[i].pose = views[src].pose;
		proj_views[i].fov = views[src].fov;
		proj_views[i].subImage.swapchain = swapchain.get_handle();
		proj_views[i].subImage.imageRect.offset = { 0, 0 };
		proj_views[i].subImage.imageRect.extent = { (int32_t)swapchain.get_width(), (int32_t)swapchain.get_height() };
		proj_views[i].subImage.imageArrayIndex = src;
	}

	XrCompositionLayerProjection layer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
	layer.space = session.get_space();
	layer.viewCount = 2;
	layer.views = proj_views;
	const XrCompositionLayerBaseHeader *layers[] = { (const XrCompositionLayerBaseHeader *)&layer };
	if (session.end_frame(layers, 1)) {
		if (frames_submitted++ == 0) {
			dxr::log_info("first frame submitted (", render_size.x, " x ", render_size.y, ", ", (int64_t)view_count, " view(s)).");
		}
	}
}

Vector2 DisplayXRInterface::_get_render_target_size() {
	return Vector2(render_size);
}

uint32_t DisplayXRInterface::_get_view_count() {
	return view_count;
}

Transform3D DisplayXRInterface::_get_camera_transform() {
	// Only used by Godot for the reference frame; the camera node is the rig.
	return Transform3D();
}

TypedArray<Transform3D> DisplayXRInterface::_get_camera_offsets(const StringName &p_tracker_name) {
	TypedArray<Transform3D> offsets;
	for (uint32_t i = 0; i < view_count; i++) {
		offsets.push_back(have_views ? to_transform(views[i].pose) : Transform3D());
	}
	return offsets;
}

TypedArray<Projection> DisplayXRInterface::_get_camera_projections(const StringName &p_tracker_name, double p_aspect, double p_z_near, double p_z_far) {
	TypedArray<Projection> projections;
	for (uint32_t i = 0; i < view_count; i++) {
		if (have_views) {
			projections.push_back(to_projection(views[i].fov, p_z_near, p_z_far));
		} else {
			projections.push_back(Projection::create_perspective(60.0, p_aspect, p_z_near, p_z_far));
		}
	}
	return projections;
}

Dictionary DisplayXRInterface::_get_system_info() const {
	Dictionary info;
	info["XRRuntimeName"] = "DisplayXR";
	info["XRRuntimeVersion"] = runtime.get_library_path();
	return info;
}

XRInterface::TrackingStatus DisplayXRInterface::_get_tracking_status() const {
	return eye_tracking ? XRInterface::XR_NORMAL_TRACKING : XRInterface::XR_NOT_TRACKING;
}

PackedStringArray DisplayXRInterface::_get_suggested_tracker_names() const {
	PackedStringArray names;
	names.push_back("head");
	return names;
}

bool DisplayXRInterface::is_display_3d() const {
	const dxr::RenderingMode *m = session.get_active_mode();
	return m && m->hardware_3d && m->view_count >= 2;
}

bool DisplayXRInterface::request_display_mode(bool p_3d) {
	if (!initialized) {
		return false;
	}
	if (is_display_3d() == p_3d) {
		// The runtime only reports actual changes; answer this one here.
		call_deferred("emit_signal", "display_mode_changed", p_3d);
		return true;
	}
	return session.request_display_mode(p_3d);
}

Dictionary DisplayXRInterface::get_display_info() const {
	const dxr::DisplayInfo &d = session.get_display_info();
	Dictionary info;
	info["valid"] = d.valid;
	info["size_meters"] = Vector2(d.width_m, d.height_m);
	info["size_pixels"] = Vector2i((int)d.pixel_width, (int)d.pixel_height);
	info["nominal_viewer"] = Vector3(d.nominal_viewer.x, d.nominal_viewer.y, d.nominal_viewer.z);
	info["recommended_view_scale"] = Vector2(d.recommended_scale_x, d.recommended_scale_y);
	if (d.has_desktop_origin) {
		info["desktop_position"] = Vector2i(d.desktop_left, d.desktop_top);
	}
	Array modes;
	for (const dxr::RenderingMode &m : session.get_modes()) {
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
	info["render_size"] = render_size;
	info["view_count"] = (int64_t)view_count;
	return info;
}
