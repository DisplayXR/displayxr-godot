// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_stereo_math.h"

#include <cmath>

using namespace godot;

namespace dxr {

namespace {

constexpr float MIN_PROJECT_DEPTH = 1.0e-4f;

Transform3D pose_transform(const XrPosef &p_pose) {
	const Quaternion q(p_pose.orientation.x, p_pose.orientation.y, p_pose.orientation.z, p_pose.orientation.w);
	return Transform3D(Basis(q.normalized()), Vector3(p_pose.position.x, p_pose.position.y, p_pose.position.z));
}

} // namespace

EyeFrustum eye_frustum(const LocatedView &p_view) {
	EyeFrustum e;
	e.pose = pose_transform(p_view.pose);
	e.tan_left = std::tan(p_view.fov.angleLeft);
	e.tan_right = std::tan(p_view.fov.angleRight);
	e.tan_up = std::tan(p_view.fov.angleUp);
	e.tan_down = std::tan(p_view.fov.angleDown);
	return e;
}

EyeFrustum cyclopean_frustum(const LocatedView &p_left, const LocatedView &p_right) {
	const EyeFrustum l = eye_frustum(p_left);
	const EyeFrustum r = eye_frustum(p_right);
	EyeFrustum c;
	c.pose = Transform3D(l.pose.basis, (l.pose.origin + r.pose.origin) * 0.5f);
	c.tan_left = 0.5f * (l.tan_left + r.tan_left);
	c.tan_right = 0.5f * (l.tan_right + r.tan_right);
	c.tan_up = 0.5f * (l.tan_up + r.tan_up);
	c.tan_down = 0.5f * (l.tan_down + r.tan_down);
	return c;
}

Vector3 frustum_direction(const EyeFrustum &p_eye, const Vector2 &p_uv) {
	const float x = p_eye.tan_left + (p_eye.tan_right - p_eye.tan_left) * p_uv.x;
	const float y = p_eye.tan_up + (p_eye.tan_down - p_eye.tan_up) * p_uv.y;
	return Vector3(x, y, -1.0f);
}

bool frustum_project(const EyeFrustum &p_eye, const Vector3 &p_eye_space, Vector2 &r_uv) {
	const float depth = -p_eye_space.z;
	if (depth <= MIN_PROJECT_DEPTH) {
		return false;
	}
	const float x = p_eye_space.x / depth;
	const float y = p_eye_space.y / depth;
	const float w = p_eye.tan_right - p_eye.tan_left;
	const float h = p_eye.tan_down - p_eye.tan_up;
	if (std::abs(w) < 1.0e-6f || std::abs(h) < 1.0e-6f) {
		return false;
	}
	r_uv = Vector2((x - p_eye.tan_left) / w, (y - p_eye.tan_up) / h);
	return true;
}

} // namespace dxr
