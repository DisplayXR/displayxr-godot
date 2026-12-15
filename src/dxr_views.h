// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The views of the current frame, shared by both paths (the plugin's own
// session and Godot's OpenXR module), and their conversion to Godot types.

#pragma once

#include "dxr_session.h"

#include <godot_cpp/variant/packed_vector3_array.hpp>
#include <godot_cpp/variant/projection.hpp>
#include <godot_cpp/variant/transform3d.hpp>
#include <godot_cpp/variant/typed_array.hpp>

namespace dxr {

class FrameViews {
public:
	// Stores this frame's locate result. Logs the first views, the views a
	// couple of seconds later, and each change of the eye tracking state.
	void set(const LocatedFrame &p_frame);
	void clear();

	bool is_valid() const { return valid; }
	bool is_tracking() const { return valid && frame.tracking; }
	const LocatedView &view(uint32_t p_index) const { return frame.views[p_index < 2 ? p_index : 0]; }

	// Godot's per-view camera offsets and projections for p_count views. Until
	// views are located: identity offsets and a plain 60 degree perspective.
	// Godot asks every frame; the arrays are reused (filled in place).
	//
	// The offsets are relative to render_origin(), not to the rig node: the
	// rig places the rendering server's camera there (DisplayXRRig). Godot
	// culls two views with one frustum (Projection::create_combined_projection)
	// built for a headset: its apex is put on the camera's y = 0 plane, and
	// its left and right extents are measured from the camera rather than
	// from the apex. Views through a window, from eyes away from the rig node,
	// then cull what both eyes see; with the camera at the apex they do not.
	godot::TypedArray<godot::Transform3D> offsets(uint32_t p_count) const;
	godot::TypedArray<godot::Projection> projections(uint32_t p_count, double p_aspect, double p_near, double p_far) const;
	// Relative to the rig node: where view 0's left plane meets view 1's
	// right plane, at the eyes' height. Identity for one view. The one the
	// last offsets() call used, so the camera matches the offsets Godot got.
	const godot::Transform3D &render_origin() const { return render_origin_cache; }

	// The eyes the views are rendered from, relative to the rig node (world
	// units). Empty until views are located.
	godot::PackedVector3Array eye_positions() const;
	// The tracked eyes in metres relative to the display centre (+X right, +Y
	// up, +Z toward the viewer). Empty until views are located.
	godot::PackedVector3Array physical_eye_positions() const;

private:
	LocatedFrame frame;
	bool valid = false;
	int64_t located = 0;
	mutable godot::TypedArray<godot::Transform3D> offsets_cache;
	mutable godot::TypedArray<godot::Projection> projections_cache;
	mutable godot::Transform3D render_origin_cache;
};

} // namespace dxr
