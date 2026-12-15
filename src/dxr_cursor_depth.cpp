// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_cursor_depth.h"

#include "dxr_stereo_math.h"

#include <cmath>

using namespace godot;

namespace dxr {

namespace {

// The default arrow hangs down-right of its tip: the body centre is
// tip + (0.3 h / aspect, 0.5 h).
const Vector2 ARROW_BODY_OFFSET(0.3f, 0.5f);

float canvas_aspect(const EyeFrustum &p_eye) {
	const float w = p_eye.tan_right - p_eye.tan_left;
	const float h = p_eye.tan_up - p_eye.tan_down;
	return (w > 0.0f && h > 0.0f) ? w / h : 1.0f;
}

} // namespace

uint32_t cursor_footprint_uv(const Vector2 &p_uv, float p_height, float p_canvas_aspect, Vector2 r_points[CURSOR_FOOTPRINT_POINTS]) {
	const float aspect = (p_canvas_aspect > 0.0f && std::isfinite(p_canvas_aspect)) ? p_canvas_aspect : 1.0f;
	uint32_t n = 0;
	r_points[n++] = p_uv;
	const Vector2 body(p_uv.x + ARROW_BODY_OFFSET.x * p_height / aspect, p_uv.y + ARROW_BODY_OFFSET.y * p_height);
	const float radius = 0.75f * p_height;
	for (int k = 0; k < 8; k++) {
		const float a = (float)k * 0.785398163f;
		r_points[n++] = Vector2(body.x + radius * std::cos(a) / aspect, body.y + radius * std::sin(a));
	}
	r_points[n++] = body;
	return n;
}

uint32_t cursor_footprint_rays(const LocatedView &p_left, const LocatedView &p_right, const Vector2 &p_uv, CursorRay r_rays[CURSOR_FOOTPRINT_RAYS]) {
	const EyeFrustum eyes[2] = { eye_frustum(p_left), eye_frustum(p_right) };
	Vector2 points[CURSOR_FOOTPRINT_POINTS];
	const uint32_t count = cursor_footprint_uv(p_uv, CURSOR_DEPTH_DEFAULT_HEIGHT, canvas_aspect(eyes[0]), points);
	uint32_t n = 0;
	for (uint32_t i = 0; i < count; i++) {
		for (const EyeFrustum &eye : eyes) {
			r_rays[n].origin = eye.pose.origin;
			r_rays[n].direction = eye.pose.basis.xform(frustum_direction(eye, points[i])).normalized();
			n++;
		}
	}
	return n;
}

bool cursor_nearest_hit(const Vector3 *p_hits, uint32_t p_count, const LocatedView &p_view, Vector3 &r_point) {
	const Vector3 forward = eye_frustum(p_view).pose.basis.xform(Vector3(0.0f, 0.0f, -1.0f));
	bool found = false;
	float best = 0.0f;
	for (uint32_t i = 0; i < p_count; i++) {
		const Vector3 &p = p_hits[i];
		if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
			continue;
		}
		const float d = p.dot(forward);
		if (!found || d < best) {
			best = d;
			r_point = p;
			found = true;
		}
	}
	return found;
}

void CursorDepthChain::chain(XrViewLocateInfo &r_locate, XrViewState &r_state, uint32_t p_spec, const Vector2 &p_uv, Source p_source,
		bool p_has_content, const Vector3 &p_nearest, float p_margin) {
	// hint -> draw info [-> options] [-> source] -> what was chained before.
	const void *next = r_locate.next;
	if (p_source == SOURCE_MEASURED) {
		source = { XR_TYPE_CURSOR_DEPTH_SOURCE_DXR };
		source.next = next;
		source.source = XR_CURSOR_DEPTH_SOURCE_MEASURED_DISPARITY_DXR;
		next = &source;
	}
	if (p_spec >= CURSOR_DEPTH_OPTIONS_SPEC && p_margin > 0.0f) {
		options = { XR_TYPE_CURSOR_DEPTH_OPTIONS_DXR };
		options.next = next;
		options.anchorMode = XR_CURSOR_DEPTH_ANCHOR_MODE_HYBRID_DXR;
		options.margin = p_margin;
		next = &options;
	}
	// The runtime's default look (the OS cursor's shape) at the OS cursor's
	// size.
	draw_info = { XR_TYPE_CURSOR_DEPTH_DRAW_INFO_DXR };
	draw_info.next = next;
	draw_info.image = XR_NULL_HANDLE;
	draw_info.sizeMeters = 0.0f;
	draw_info.visible = XR_TRUE;

	hint = { XR_TYPE_CURSOR_DEPTH_HINT_DXR };
	hint.next = &draw_info;
	hint.cursorUV = { p_uv.x, p_uv.y };
	hint.hasContent = p_has_content ? XR_TRUE : XR_FALSE;
	hint.nearestPoint = { p_nearest.x, p_nearest.y, p_nearest.z };
	hint.cursorHeight = 0.0f; // the runtime's default
	r_locate.next = &hint;

	placement = { XR_TYPE_CURSOR_DEPTH_PLACEMENT_DXR };
	placement.next = r_state.next;
	draw_state = { XR_TYPE_CURSOR_DEPTH_DRAW_STATE_DXR };
	draw_state.next = &placement;
	r_state.next = &draw_state;
}

} // namespace dxr
