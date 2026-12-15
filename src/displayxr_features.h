// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRFeatures: the depth-aware cursor (dxr_cursor_depth.h) and the
// display zone (dxr_display_zone.h) on one session path. The plugin's own
// session and the OpenXR wrapper each own one; what scripts and the project
// settings ask for (Requests) is shared, so it holds whichever path runs.
//
// Each frame, before the render size and the views are worked out:
// begin_frame() (the zone's pixel rect). The path's xrLocateViews takes this
// object as its LocateHook: the zone in front of the rig, and the cursor
// request with the pointer and the content under it. The projection layer
// gets the zone from chain_projection_layer().
//
// The cursor's physics source casts the footprint rays (both eyes, from the
// last frame's views) into the current DisplayXR rig's world. While the
// runtime draws the cursor, the OS cursor is hidden over the game window
// (Input mouse mode), and shown again whenever it stops drawing.

#pragma once

#include "dxr_cursor_depth.h"
#include "dxr_display_zone.h"
#include "dxr_views.h"

#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/physics_intersect_ray_result3d.hpp>
#include <godot_cpp/classes/physics_ray_query_parameters3d.hpp>
#include <godot_cpp/variant/packed_vector3_array.hpp>
#include <godot_cpp/variant/rect2.hpp>

#include <vector>

namespace godot {

class DisplayXRRig;

class DisplayXRFeatures final : public dxr::LocateHook {
public:
	// Same values as DisplayXRInterface::CursorDepthSource / CursorDepthState.
	enum CursorSource {
		CURSOR_SOURCE_AUTO,
		CURSOR_SOURCE_MEASURED,
		CURSOR_SOURCE_PHYSICS,
	};
	enum CursorState {
		CURSOR_OFF,
		CURSOR_UNSUPPORTED,
		CURSOR_IDLE,
		CURSOR_ON_GLASS,
		CURSOR_LIFTED,
	};

	// What the game asks for, on whichever path runs.
	struct Requests {
		bool cursor_enabled = false;
		int cursor_source = CURSOR_SOURCE_AUTO;
		float cursor_margin = 0.0f; // eye baselines; 0 = the runtime's default
		bool cursor_hide_os = true;
		uint32_t cursor_collision_mask = 0xFFFFFFFF;
		// set_cursor_depth_hit_point(): used by the next locate only.
		bool hit_point_set = false;
		bool hit_point_has_content = false;
		Vector3 hit_point; // world
		uint64_t hit_point_frame = 0;

		bool zone_wanted = false;
		Rect2 zone_rect; // the window's client pixels
		float zone_feather = 0.0f; // window pixels
	};
	static Requests &requests();

	// Project settings (displayxr/cursor_depth/*), read into requests().
	static void register_project_settings();

	// The extensions the features use, enabled when the runtime offers them
	// at a usable version.
	struct Extensions {
		uint32_t cursor_depth = 0; // spec version; 0 = off
		bool local_3d_zone = false;
		uint32_t display_zones = 0; // spec version; 0 = off
	};
	// Local2D layers: spec 4 moved the structure type values.
	static constexpr uint32_t LOCAL_3D_ZONE_MIN_SPEC = 4;
	static Extensions pick_extensions(PFN_xrGetInstanceProcAddr p_gipa, std::vector<const char *> &r_names);

	~DisplayXRFeatures();

	// The path's session was created; p_views are its located views.
	void attach(const dxr::Session *p_session, const dxr::FrameViews *p_views, const Extensions &p_extensions);
	// The session ends: the OS cursor comes back. p_signal: tell scripts.
	void detach(bool p_signal);
	// The session stops running frames: the runtime draws no cursor.
	void stop_cursor();

	// Once a frame, before the render size and the locate.
	void begin_frame();
	// Godot's OpenXR module path: the hint-bearing locate uses Godot's play
	// space, as the runtime draws the cursor only for a projection layer in
	// the locate's space.
	void set_locate_space(XrSpace p_space) { locate_space = p_space; }

	// The window layout with the zone's view size while a zone is active. The
	// OpenXR module path renders that region of its fixed swapchain; the
	// plugin's own session keeps the window layout (see update_render_target).
	dxr::ViewLayout view_layout(const dxr::ViewLayout &p_window) const { return zone.view_layout(p_window); }
	// Godot's own xrLocateViews (OpenXR module path): the zone in front of
	// p_next (the rig).
	const void *chain_godot_locate(const void *p_next) { return zone.chain_locate(godot_locate_zone, p_next); }
	const void *chain_projection_layer(const void *p_next) { return zone.chain_submit(p_next); }

	bool has_local_2d() const { return extensions.local_3d_zone; }
	uint32_t get_cursor_spec() const { return extensions.cursor_depth; }
	CursorState get_cursor_state() const { return cursor_state; }
	bool is_cursor_drawn() const { return cursor_shown; }
	bool is_zone_active() const { return zone.is_active(); }
	// The part of the main viewport the 3D views fill (the zone), in the
	// viewport's 2D units.
	const Rect2 &get_zone_canvas() const { return zone_canvas; }
	// Origin, direction pairs in the world for the pointer this frame; empty
	// when there is no pointer over the 3D canvas or no DisplayXR rig.
	PackedVector3Array get_footprint_rays() const;

	// dxr::LocateHook.
	void before_locate(XrViewLocateInfo &r_locate, XrViewState &r_state) override;
	void after_locate(bool p_located) override;

private:
	DisplayXRRig *find_rig() const;
	// The pointer in canvas UV (the window, or the zone); false off the
	// canvas, captured, or outside the window.
	bool pointer_uv(Vector2 &r_uv) const;
	// The physics source: the content point under the footprint nearest the
	// viewer, in the rig's space. False when nothing is there.
	bool cast_footprint(const Vector2 &p_uv, Vector3 &r_nearest);
	// A hit point the script set for this frame: true, with or without content.
	bool manual_point(bool &r_has_content, Vector3 &r_nearest) const;
	void set_cursor_shown(bool p_shown, bool p_signal);
	void keep_os_cursor_hidden();

	const dxr::Session *session = nullptr;
	const dxr::FrameViews *views = nullptr;
	Extensions extensions;
	XrSpace locate_space = XR_NULL_HANDLE;

	dxr::DisplayZone zone;
	Rect2 zone_canvas;
	XrDisplayZoneDXR own_locate_zone = {};
	XrDisplayZoneDXR godot_locate_zone = {};

	dxr::CursorDepthChain cursor_chain;
	bool cursor_requested = false; // this locate carries the hint
	bool located = false; // a locate since the last begin_frame()
	CursorState cursor_state = CURSOR_OFF;
	bool cursor_shown = false; // the runtime draws it
	bool cursor_logged = false;
	bool unsupported_logged = false;
	int cursor_transitions_logged = 0;
	bool auto_on_colliders = false; // Auto found a collider: casts from now on
	// The mouse mode the OS cursor was hidden from, and the one set.
	bool os_cursor_hidden = false;
	Input::MouseMode hidden_from = Input::MOUSE_MODE_VISIBLE;
	Input::MouseMode hidden_to = Input::MOUSE_MODE_HIDDEN;

	Ref<PhysicsRayQueryParameters3D> ray_query;
	Ref<PhysicsIntersectRayResult3D> ray_result;
};

} // namespace godot
