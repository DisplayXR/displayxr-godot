// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The depth-aware cursor (XR_DXR_cursor_depth): while content pops out of the
// display under the mouse, the runtime draws the cursor in stereo, just in
// front of that content; elsewhere the OS cursor stays the cursor.
//
// As in the Unity plugin, the runtime always draws (spec 5+, its default
// look). The app says where the pointer is (canvas UV) and either the nearest
// content point under the cursor footprint, or asks the runtime to measure
// the disparity of the submitted views itself (spec 7+). This file holds the
// chain for one xrLocateViews and the footprint math (the same rules as the
// Unity plugin's displayxr_cursor_depth_math.h); displayxr_features.cpp finds
// the pointer, casts the rays and hides the OS cursor.

#pragma once

#include "dxr_session.h"

#include <openxr/XR_DXR_cursor_depth.h>

#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>

namespace dxr {

// The runtime draws the cursor from spec 5; anchor mode and margin came in 3;
// the measured disparity in 7.
constexpr uint32_t CURSOR_DEPTH_DRAW_SPEC = 5;
constexpr uint32_t CURSOR_DEPTH_OPTIONS_SPEC = 3;
constexpr uint32_t CURSOR_DEPTH_MEASURED_SPEC = 7;

// The runtime's default cursor height, a fraction of the canvas height.
constexpr float CURSOR_DEPTH_DEFAULT_HEIGHT = 0.03f;
constexpr uint32_t CURSOR_FOOTPRINT_POINTS = 10;
constexpr uint32_t CURSOR_FOOTPRINT_RAYS = 2 * CURSOR_FOOTPRINT_POINTS;

// A ray in the rig node's space (the locate space: the rig pose is identity).
struct CursorRay {
	godot::Vector3 origin;
	godot::Vector3 direction; // normalized
};

// The cursor footprint in canvas UV ((0, 0) top-left): the hotspot, 8 points
// on a circle around the default arrow's body, and the body centre. Returns
// the point count.
uint32_t cursor_footprint_uv(const godot::Vector2 &p_uv, float p_height, float p_canvas_aspect,
		godot::Vector2 r_points[CURSOR_FOOTPRINT_POINTS]);

// Rays from both views through every footprint point of the pointer at p_uv.
// Returns the ray count.
uint32_t cursor_footprint_rays(const LocatedView &p_left, const LocatedView &p_right, const godot::Vector2 &p_uv,
		CursorRay r_rays[CURSOR_FOOTPRINT_RAYS]);

// The hint's nearest point: of p_hits (rig space), the one nearest the viewer
// along p_view's forward axis. False when there is none.
bool cursor_nearest_hit(const godot::Vector3 *p_hits, uint32_t p_count, const LocatedView &p_view, godot::Vector3 &r_point);

// The cursor structs of one xrLocateViews call. Kept until the call returns.
class CursorDepthChain {
public:
	enum Source {
		SOURCE_APP_POINT, // the app gives the nearest point (or none)
		SOURCE_MEASURED, // the runtime measures the disparity (spec 7+)
	};

	// Puts the request in front of r_locate.next and the draw state in front
	// of r_state.next. p_margin <= 0: the runtime's default.
	void chain(XrViewLocateInfo &r_locate, XrViewState &r_state, uint32_t p_spec, const godot::Vector2 &p_uv, Source p_source,
			bool p_has_content, const godot::Vector3 &p_nearest, float p_margin);

	// After the locate: the runtime draws the cursor this frame.
	bool will_draw() const { return draw_state.willDraw == XR_TRUE; }
	// Filtered disparity in eye baselines (0 on the glass, < 0 in front).
	float get_disparity() const { return placement.disparity; }

private:
	XrCursorDepthHintDXR hint = {};
	XrCursorDepthDrawInfoDXR draw_info = {};
	XrCursorDepthOptionsDXR options = {};
	XrCursorDepthSourceDXR source = {};
	XrCursorDepthDrawStateDXR draw_state = {};
	XrCursorDepthPlacementDXR placement = {};
};

} // namespace dxr
