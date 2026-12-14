// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_views.h"

#include <godot_cpp/core/math.hpp>

#include <cmath>

using namespace godot;

namespace dxr {

namespace {

// The views are logged once more after this many frames, when the display
// processor has settled (the first locate often has the nominal viewer).
constexpr int64_t LOG_VIEWS_AGAIN_AT = 120;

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

Vector3 to_vector3(const XrVector3f &p_v) {
	return Vector3(p_v.x, p_v.y, p_v.z);
}

void log_views(const LocatedFrame &p_frame) {
	for (int i = 0; i < 2; i++) {
		const XrPosef &p = p_frame.views[i].pose;
		const XrFovf &f = p_frame.views[i].fov;
		log_info("view ", i, ": eye (", p.position.x, ", ", p.position.y, ", ", p.position.z, "), fov L/R/U/D ",
				Math::rad_to_deg(f.angleLeft), " / ", Math::rad_to_deg(f.angleRight), " / ",
				Math::rad_to_deg(f.angleUp), " / ", Math::rad_to_deg(f.angleDown), " deg",
				p_frame.tracking ? " (eye tracked)" : "");
	}
}

} // namespace

void FrameViews::set(const LocatedFrame &p_frame) {
	if (valid && p_frame.tracking != frame.tracking) {
		const XrVector3f &l = p_frame.physical_eyes[0];
		const XrVector3f &r = p_frame.physical_eyes[1];
		log_info(p_frame.tracking ? "eye tracking on" : "eye tracking off", ": eyes at (", l.x, ", ", l.y, ", ", l.z,
				") and (", r.x, ", ", r.y, ", ", r.z, ") m from the display centre");
	}
	if (!valid || located == LOG_VIEWS_AGAIN_AT) {
		log_views(p_frame);
	}
	frame = p_frame;
	valid = true;
	located++;
}

void FrameViews::clear() {
	frame = LocatedFrame();
	valid = false;
	located = 0;
}

TypedArray<Transform3D> FrameViews::offsets(uint32_t p_count) const {
	if (offsets_cache.size() != (int64_t)p_count) {
		offsets_cache.resize(p_count);
	}
	for (uint32_t i = 0; i < p_count; i++) {
		offsets_cache[i] = valid ? to_transform(view(i).pose) : Transform3D();
	}
	return offsets_cache;
}

TypedArray<Projection> FrameViews::projections(uint32_t p_count, double p_aspect, double p_near, double p_far) const {
	if (projections_cache.size() != (int64_t)p_count) {
		projections_cache.resize(p_count);
	}
	for (uint32_t i = 0; i < p_count; i++) {
		projections_cache[i] = valid ? to_projection(view(i).fov, p_near, p_far) : Projection::create_perspective(60.0, p_aspect, p_near, p_far);
	}
	return projections_cache;
}

PackedVector3Array FrameViews::eye_positions() const {
	PackedVector3Array result;
	if (valid) {
		result.push_back(to_vector3(frame.views[0].pose.position));
		result.push_back(to_vector3(frame.views[1].pose.position));
	}
	return result;
}

PackedVector3Array FrameViews::physical_eye_positions() const {
	PackedVector3Array result;
	if (valid) {
		result.push_back(to_vector3(frame.physical_eyes[0]));
		result.push_back(to_vector3(frame.physical_eyes[1]));
	}
	return result;
}

} // namespace dxr
