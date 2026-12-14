// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Screen <-> world through a located view: the off-axis frustum the runtime
// gives each eye (pose relative to the rig node, fov angles). Used for stereo
// picking and the cursor footprint. Pure math, no Godot servers.

#pragma once

#include "dxr_session.h"

#include <godot_cpp/variant/transform3d.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector3.hpp>

namespace dxr {

// The frustum of one eye in the rig node's space: its pose and the tangents
// of its fov angles (left and down are negative).
struct EyeFrustum {
	godot::Transform3D pose; // eye -> rig node
	float tan_left = -0.5f;
	float tan_right = 0.5f;
	float tan_up = 0.3f;
	float tan_down = -0.3f;
};

EyeFrustum eye_frustum(const LocatedView &p_view);

// The midpoint eye of a pair: the eye between the two, through the same
// window (exact when both eyes sit at the same depth and orientation, as the
// runtime's views do).
EyeFrustum cyclopean_frustum(const LocatedView &p_left, const LocatedView &p_right);

// p_uv: the point in the window, (0, 0) top-left, (1, 1) bottom-right. The
// view covers the whole window. Returns the eye-space direction (z = -1).
godot::Vector3 frustum_direction(const EyeFrustum &p_eye, const godot::Vector2 &p_uv);

// The window point of an eye-space position; false when it is at or behind
// the eye plane.
bool frustum_project(const EyeFrustum &p_eye, const godot::Vector3 &p_eye_space, godot::Vector2 &r_uv);

} // namespace dxr
