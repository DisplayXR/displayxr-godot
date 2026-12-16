// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_features.h"

#include "displayxr_interface.h"
#include "displayxr_rig.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/physics_direct_space_state3d.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/classes/world3d.hpp>

namespace godot {

namespace {

const char *SETTING_CURSOR_ENABLED = "displayxr/cursor_depth/enabled";
const char *SETTING_CURSOR_SOURCE = "displayxr/cursor_depth/source";
const char *SETTING_CURSOR_MARGIN = "displayxr/cursor_depth/margin";
const char *SETTING_CURSOR_HIDE_OS = "displayxr/cursor_depth/hide_os_cursor";
const char *SETTING_CURSOR_MASK = "displayxr/cursor_depth/collision_mask";

const char *source_name(int p_source) {
	switch (p_source) {
		case DisplayXRFeatures::CURSOR_SOURCE_MEASURED:
			return "measured";
		case DisplayXRFeatures::CURSOR_SOURCE_PHYSICS:
			return "physics";
		default:
			return "auto";
	}
}

// Logged willDraw changes per session: the first lift and the first return
// to the glass. The cursor_depth_shown_changed signal reports every one.
constexpr int MAX_LOGGED_TRANSITIONS = 2;

} // namespace

DisplayXRFeatures::Requests &DisplayXRFeatures::requests() {
	static Requests shared;
	return shared;
}

void DisplayXRFeatures::register_project_settings() {
	dxr::add_setting(SETTING_CURSOR_ENABLED, false);
	dxr::add_setting(SETTING_CURSOR_SOURCE, (int)CURSOR_SOURCE_AUTO, PROPERTY_HINT_ENUM, "Auto,Measured,Physics");
	dxr::add_setting(SETTING_CURSOR_MARGIN, 0.0, PROPERTY_HINT_RANGE, "0,0.1,0.001");
	dxr::add_setting(SETTING_CURSOR_HIDE_OS, true);
	dxr::add_setting(SETTING_CURSOR_MASK, (int64_t)0xFFFFFFFF, PROPERTY_HINT_LAYERS_3D_PHYSICS);

	// The starting values; scripts change them through the DisplayXR singleton.
	Requests &r = requests();
	r.cursor_enabled = (bool)dxr::get_setting(SETTING_CURSOR_ENABLED, false);
	r.cursor_source = CLAMP((int)dxr::get_setting(SETTING_CURSOR_SOURCE, 0), (int)CURSOR_SOURCE_AUTO, (int)CURSOR_SOURCE_PHYSICS);
	r.cursor_margin = (float)(double)dxr::get_setting(SETTING_CURSOR_MARGIN, 0.0);
	r.cursor_hide_os = (bool)dxr::get_setting(SETTING_CURSOR_HIDE_OS, true);
	r.cursor_collision_mask = (uint32_t)(int64_t)dxr::get_setting(SETTING_CURSOR_MASK, (int64_t)0xFFFFFFFF);
}

DisplayXRFeatures::Extensions DisplayXRFeatures::pick_extensions(PFN_xrGetInstanceProcAddr p_gipa, std::vector<const char *> &r_names) {
	Extensions ext;
	// Below spec 5 the runtime does not draw the cursor, and the plugin
	// draws none of its own: the plain OS cursor, as without the extension.
	const uint32_t cursor = dxr::Session::extension_version(p_gipa, XR_DXR_CURSOR_DEPTH_EXTENSION_NAME);
	if (cursor >= dxr::CURSOR_DEPTH_DRAW_SPEC) {
		r_names.push_back(XR_DXR_CURSOR_DEPTH_EXTENSION_NAME);
		ext.cursor_depth = cursor;
	}
	// Local2D layers came with spec 3, but spec 4 moved the structure type
	// values to the ones in our header.
	const uint32_t local = dxr::Session::extension_version(p_gipa, XR_DXR_LOCAL_3D_ZONE_EXTENSION_NAME);
	if (local >= LOCAL_3D_ZONE_MIN_SPEC) {
		r_names.push_back(XR_DXR_LOCAL_3D_ZONE_EXTENSION_NAME);
		ext.local_3d_zone = true;
	}
	// Zones only together with local_3d_zone (and the view rig, which is
	// always on): the instance would not be created otherwise.
	const uint32_t zones = dxr::Session::extension_version(p_gipa, XR_DXR_DISPLAY_ZONES_EXTENSION_NAME);
	if (ext.local_3d_zone && zones != 0) {
		r_names.push_back(XR_DXR_DISPLAY_ZONES_EXTENSION_NAME);
		ext.display_zones = zones;
	}
	return ext;
}

DisplayXRFeatures::~DisplayXRFeatures() {
	detach(false);
}

void DisplayXRFeatures::attach(const dxr::Session *p_session, const dxr::FrameViews *p_views, const Extensions &p_extensions) {
	detach(false);
	session = p_session;
	views = p_views;
	extensions = p_extensions;
	zone.attach(*p_session, p_extensions.display_zones);
	dxr::log_info("cursor depth ", extensions.cursor_depth >= dxr::CURSOR_DEPTH_DRAW_SPEC ? "spec " + String::num_int64(extensions.cursor_depth) : String("off"),
			", display zones ", zone.is_available() ? "on" : "off", ", Local2D layers ", extensions.local_3d_zone ? "on" : "off", ".");
}

void DisplayXRFeatures::detach(bool p_signal) {
	set_cursor_shown(false, p_signal);
	cursor_state = CURSOR_OFF;
	cursor_requested = false;
	located = false;
	cursor_logged = false;
	unsupported_logged = false;
	cursor_transitions_logged = 0;
	auto_on_colliders = false;
	zone.detach();
	zone_canvas = Rect2();
	session = nullptr;
	views = nullptr;
	extensions = Extensions();
	locate_space = XR_NULL_HANDLE;
	ray_query.unref();
	ray_result.unref();
}

void DisplayXRFeatures::stop_cursor() {
	set_cursor_shown(false, true);
	cursor_requested = false;
	cursor_state = requests().cursor_enabled ? CURSOR_IDLE : CURSOR_OFF;
}

void DisplayXRFeatures::begin_frame() {
	if (!session) {
		return;
	}
	// No locate since the last frame (the session stopped, or the frame was
	// not run): the runtime draws no cursor.
	if (!located) {
		stop_cursor();
	}
	located = false;

	// The zone in the window's client pixels, where the runtime presents. The
	// script gives it in those pixels: the main viewport's 2D units follow the
	// render size, so a rect in them would move when the mode changes.
	const Requests &req = requests();
	XrRect2Di pixels = {};
	zone_canvas = Rect2();
	if (req.zone_wanted && zone.is_available()) {
		const Vector2i start = Vector2i(req.zone_rect.position.round());
		const Vector2i end = Vector2i(req.zone_rect.get_end().round());
		const Rect2i window(Point2i(), DisplayServer::get_singleton()->window_get_size(0));
		const Rect2i rect = Rect2i(start, end - start).intersection(window);
		if (rect.has_area()) {
			pixels.offset = { rect.position.x, rect.position.y };
			pixels.extent = { rect.size.x, rect.size.y };
			// The same rect in the main viewport's 2D units, for picking.
			SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
			if (Window *root = tree ? tree->get_root() : nullptr) {
				zone_canvas = root->get_screen_transform().affine_inverse().xform(Rect2(rect));
			}
		}
	}
	zone.set(pixels, req.zone_feather);
}

void DisplayXRFeatures::before_locate(XrViewLocateInfo &r_locate, XrViewState &r_state) {
	// On Godot's OpenXR module: its play space, the space of the views Godot
	// submits, whatever else is chained (the cursor must not move them).
	if (locate_space != XR_NULL_HANDLE) {
		r_locate.space = locate_space;
	}
	// The zone right in front of the rig, as on Godot's own locate.
	r_locate.next = zone.chain_locate(own_locate_zone, r_locate.next);

	cursor_requested = false;
	const Requests &req = requests();
	if (!req.cursor_enabled) {
		cursor_state = CURSOR_OFF;
		auto_on_colliders = false;
		return;
	}
	const uint32_t spec = extensions.cursor_depth;
	const bool can_measure = spec >= dxr::CURSOR_DEPTH_MEASURED_SPEC;
	if (spec < dxr::CURSOR_DEPTH_DRAW_SPEC || (req.cursor_source == CURSOR_SOURCE_MEASURED && !can_measure)) {
		if (!unsupported_logged) {
			unsupported_logged = true;
			dxr::log_info("the depth cursor (source ", source_name(req.cursor_source), ") needs ", XR_DXR_CURSOR_DEPTH_EXTENSION_NAME, " spec ",
					req.cursor_source == CURSOR_SOURCE_MEASURED ? 7 : 5, "; the runtime has ", spec == 0 ? String("none") : "spec " + String::num_int64(spec),
					". Keeping the OS cursor.");
		}
		cursor_state = CURSOR_UNSUPPORTED;
		return;
	}
	Vector2 uv;
	if (!pointer_uv(uv)) {
		cursor_state = CURSOR_IDLE;
		return;
	}

	// A hit point the script set wins. Auto casts rays at the game's
	// colliders and, until a cast first finds one, lets the runtime measure
	// (where it can: not in a zones frame, where it reports no content). Once
	// the casts work it stays on them for the session, as Unity's Auto stays
	// on scene depth: "nothing under the cursor" is an answer too. Measuring
	// fails on flat colours, so flipping back would lift and sink the cursor.
	dxr::CursorDepthChain::Source source = dxr::CursorDepthChain::SOURCE_APP_POINT;
	bool has_content = false;
	Vector3 nearest;
	if (!manual_point(has_content, nearest)) {
		if (req.cursor_source == CURSOR_SOURCE_MEASURED) {
			source = dxr::CursorDepthChain::SOURCE_MEASURED;
		} else {
			has_content = cast_footprint(uv, nearest);
			if (req.cursor_source == CURSOR_SOURCE_AUTO && has_content && !auto_on_colliders) {
				auto_on_colliders = true;
				if (cursor_logged) {
					dxr::log_info("depth cursor: auto now uses the game's colliders.");
				}
			}
			if (req.cursor_source == CURSOR_SOURCE_AUTO && !auto_on_colliders && can_measure && !zone.is_active()) {
				source = dxr::CursorDepthChain::SOURCE_MEASURED;
			}
		}
	}
	cursor_chain.chain(r_locate, r_state, spec, uv, source, has_content, nearest, req.cursor_margin);
	cursor_requested = true;
	if (!cursor_logged) {
		cursor_logged = true;
		dxr::log_info("depth cursor on: source ", source_name(req.cursor_source), " (",
				source == dxr::CursorDepthChain::SOURCE_MEASURED ? "measured by the runtime" : "content point from the game", "), runtime spec ",
				(int64_t)spec, ".");
	}
}

void DisplayXRFeatures::after_locate(bool p_located) {
	located = true;
	if (!cursor_requested) {
		set_cursor_shown(false, true);
		return;
	}
	const bool draw = p_located && cursor_chain.will_draw();
	cursor_state = draw ? CURSOR_LIFTED : CURSOR_ON_GLASS;
	set_cursor_shown(draw, true);
	if (draw) {
		keep_os_cursor_hidden();
	}
}

void DisplayXRFeatures::keep_os_cursor_hidden() {
	// The game showed the mouse again while the runtime draws (a menu that
	// sets its own mouse mode): hide it again, and bring that mode back after.
	if (!os_cursor_hidden || !requests().cursor_hide_os) {
		return;
	}
	Input *input = Input::get_singleton();
	const Input::MouseMode mode = input->get_mouse_mode();
	if (mode == Input::MOUSE_MODE_VISIBLE || mode == Input::MOUSE_MODE_CONFINED) {
		hidden_from = mode;
		hidden_to = mode == Input::MOUSE_MODE_VISIBLE ? Input::MOUSE_MODE_HIDDEN : Input::MOUSE_MODE_CONFINED_HIDDEN;
		input->set_mouse_mode(hidden_to);
	}
}

DisplayXRRig *DisplayXRFeatures::find_rig() const {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	Window *root = tree ? tree->get_root() : nullptr;
	DisplayXRRig *rig = root ? Object::cast_to<DisplayXRRig>(root->get_camera_3d()) : nullptr;
	return rig && rig->is_xr_active() ? rig : nullptr;
}

bool DisplayXRFeatures::pointer_uv(Vector2 &r_uv) const {
	if (Input::get_singleton()->get_mouse_mode() == Input::MOUSE_MODE_CAPTURED) {
		return false; // no pointer (mouse look)
	}
	DisplayServer *ds = DisplayServer::get_singleton();
	if (!ds->window_can_draw(DisplayServer::MAIN_WINDOW_ID)) { // minimized
		return false;
	}
	// Client pixels of the game window, which the runtime's window covers.
	const Size2i window = ds->window_get_size(0);
	const Point2i pointer = ds->mouse_get_position() - ds->window_get_position(0);
	if (!Rect2i(Point2i(), window).has_point(pointer)) {
		return false;
	}
	// The canvas is the one the located views frame: the zone, or the window.
	Vector2 origin;
	Vector2 size(window);
	if (zone.is_active()) {
		const XrRect2Di &rect = zone.get_rect();
		origin = Vector2((real_t)rect.offset.x, (real_t)rect.offset.y);
		size = Vector2((real_t)rect.extent.width, (real_t)rect.extent.height);
	}
	if (size.x <= 0.0f || size.y <= 0.0f) {
		return false;
	}
	r_uv = (Vector2(pointer) - origin) / size;
	return r_uv.x >= 0.0f && r_uv.x <= 1.0f && r_uv.y >= 0.0f && r_uv.y <= 1.0f;
}

bool DisplayXRFeatures::manual_point(bool &r_has_content, Vector3 &r_nearest) const {
	const Requests &req = requests();
	// Set in the last frame's scripts: this frame's locate runs before them.
	if (!req.hit_point_set || Engine::get_singleton()->get_process_frames() > req.hit_point_frame + 1) {
		return false;
	}
	r_has_content = false;
	if (req.hit_point_has_content) {
		if (const DisplayXRRig *rig = find_rig()) {
			// The locate space is the rig's.
			r_nearest = rig->get_camera_transform().affine_inverse().xform(req.hit_point);
			r_has_content = true;
		}
	}
	return true;
}

bool DisplayXRFeatures::cast_footprint(const Vector2 &p_uv, Vector3 &r_nearest) {
	const DisplayXRRig *rig = find_rig();
	if (!rig || !views || !views->is_valid()) {
		return false;
	}
	Ref<World3D> world = rig->get_world_3d();
	PhysicsDirectSpaceState3D *space = world.is_valid() ? world->get_direct_space_state() : nullptr;
	if (!space) {
		return false;
	}
	if (ray_query.is_null()) {
		ray_query.instantiate();
		ray_result.instantiate();
		ray_query->set_collide_with_areas(false);
	}
	ray_query->set_collision_mask(requests().cursor_collision_mask);

	// The last frame's views: the runtime's smoothing absorbs the lag.
	dxr::CursorRay rays[dxr::CURSOR_FOOTPRINT_RAYS];
	const uint32_t count = dxr::cursor_footprint_rays(views->view(0), views->view(1), p_uv, rays);
	const Transform3D to_world = rig->get_camera_transform();
	const Transform3D to_rig = to_world.affine_inverse();
	const real_t reach = rig->get_far();
	Vector3 hits[dxr::CURSOR_FOOTPRINT_RAYS];
	uint32_t hit_count = 0;
	for (uint32_t i = 0; i < count; i++) {
		const Vector3 from = to_world.xform(rays[i].origin);
		const Vector3 direction = to_world.basis.xform(rays[i].direction).normalized();
		ray_query->set_from(from);
		ray_query->set_to(from + direction * reach);
		if (space->intersect_ray_into(ray_query, ray_result)) {
			hits[hit_count++] = to_rig.xform(ray_result->get_position());
		}
	}
	return dxr::cursor_nearest_hit(hits, hit_count, views->view(0), r_nearest);
}

PackedVector3Array DisplayXRFeatures::get_footprint_rays() const {
	PackedVector3Array out;
	const DisplayXRRig *rig = find_rig();
	Vector2 uv;
	if (!rig || !views || !views->is_valid() || !pointer_uv(uv)) {
		return out;
	}
	dxr::CursorRay rays[dxr::CURSOR_FOOTPRINT_RAYS];
	const uint32_t count = dxr::cursor_footprint_rays(views->view(0), views->view(1), uv, rays);
	const Transform3D to_world = rig->get_camera_transform();
	out.resize(count * 2);
	for (uint32_t i = 0; i < count; i++) {
		out.set(i * 2, to_world.xform(rays[i].origin));
		out.set(i * 2 + 1, to_world.basis.xform(rays[i].direction).normalized());
	}
	return out;
}

void DisplayXRFeatures::set_cursor_shown(bool p_shown, bool p_signal) {
	if (p_shown == cursor_shown) {
		return;
	}
	cursor_shown = p_shown;
	// Over the game window the OS cursor follows Godot's mouse mode (the
	// runtime's window lets the mouse through to it). Hidden only if it
	// shows, and shown again only if it is still the mode set here.
	if (p_shown && requests().cursor_hide_os) {
		Input *input = Input::get_singleton();
		const Input::MouseMode mode = input->get_mouse_mode();
		if (mode == Input::MOUSE_MODE_VISIBLE || mode == Input::MOUSE_MODE_CONFINED) {
			hidden_from = mode;
			hidden_to = mode == Input::MOUSE_MODE_VISIBLE ? Input::MOUSE_MODE_HIDDEN : Input::MOUSE_MODE_CONFINED_HIDDEN;
			input->set_mouse_mode(hidden_to);
			os_cursor_hidden = true;
		}
	} else if (!p_shown && os_cursor_hidden) {
		os_cursor_hidden = false;
		Input *input = Input::get_singleton();
		if (input && input->get_mouse_mode() == hidden_to) {
			input->set_mouse_mode(hidden_from);
		}
	}
	if (cursor_transitions_logged < MAX_LOGGED_TRANSITIONS) {
		cursor_transitions_logged++;
		dxr::log_info(p_shown ? "the runtime draws the depth cursor." : "the depth cursor is on the glass: OS cursor.");
	}
	if (p_signal) {
		if (DisplayXRInterface *xr = DisplayXRInterface::get_singleton()) {
			xr->emit_signal("cursor_depth_shown_changed", p_shown);
		}
	}
}

} // namespace godot
