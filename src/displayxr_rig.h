// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The two rig nodes, the Godot counterparts of the Unity/Unreal components:
//
//   DisplayXRCamera   camera-centric: a normal game camera; eye tracking
//                     moves the two eyes around it.
//   DisplayXRDisplay  display-centric: the node is the center of a virtual
//                     window into the scene; the scene sits behind it (-Z).
//
// Both are XRCamera3D nodes, so Godot's XR rendering uses them directly:
// the node's transform is the rig pose and the runtime supplies each eye's
// offset and off-axis projection. When DisplayXR is not running (no runtime,
// wrong renderer), and in the editor's camera preview, the node is a plain
// camera with the rig's framing.
//
// Picking: Godot's own screen-to-ray math uses one symmetric frustum at the
// node, which misses on an off-axis stereo pair (and Godot turns its object
// picking off in stereo). The rig offers the stereo versions (cyclopean or
// per eye), and takes over the viewport's physics object picking with them
// while its view is not Camera3D's (stereo, or the display rig's plain eye in
// front of the display), so CollisionObject3D input_event and mouse_entered /
// mouse_exited keep working.
//
// The nodes do their work in notifications (not _ready / _process), so a
// script that extends them keeps their behaviour.

#pragma once

#include "dxr_session.h"
#include "dxr_stereo_math.h"

#include <godot_cpp/classes/collision_object3d.hpp>
#include <godot_cpp/classes/input_event.hpp>
#include <godot_cpp/classes/physics_intersect_ray_result3d.hpp>
#include <godot_cpp/classes/physics_ray_query_parameters3d.hpp>
#include <godot_cpp/classes/xr_camera3d.hpp>
#include <godot_cpp/variant/typed_array.hpp>

#include <vector>

namespace godot {

class DisplayXRInterface;

class DisplayXRRig : public XRCamera3D {
	GDCLASS(DisplayXRRig, XRCamera3D);

public:
	enum Eye {
		EYE_CENTER, // between the two eyes (what a viewer points at)
		EYE_LEFT,
		EYE_RIGHT,
	};

	DisplayXRRig();

	PackedStringArray _get_configuration_warnings() const override;

	void set_auto_start(bool p_enabled) { auto_start = p_enabled; }
	bool get_auto_start() const { return auto_start; }
	void set_restart_on_focus(bool p_enabled);
	bool get_restart_on_focus() const { return restart_on_focus; }
	void set_ipd_factor(float p_value);
	float get_ipd_factor() const { return ipd_factor; }
	void set_parallax_factor(float p_value);
	float get_parallax_factor() const { return parallax_factor; }
	void set_stereo_object_picking(bool p_enabled);
	bool get_stereo_object_picking() const { return stereo_object_picking; }

	// Starts DisplayXR and switches the viewport to XR. Returns false (and
	// leaves a plain camera) when it cannot start.
	bool start();
	// DisplayXR renders through this rig's tracker (it may not be current).
	bool is_xr_active() const { return xr_active; }

	// Stereo picking. Screen points are in the viewport's 2D units, the
	// coordinates of its input events (see DisplayXRInterface's root canvas
	// transform). While the rig is not rendering DisplayXR's views, the plain
	// camera's answer (every eye is the plain eye).
	Vector3 project_stereo_ray_origin(const Vector2 &p_screen_point, Eye p_eye = EYE_CENTER) const;
	Vector3 project_stereo_ray_normal(const Vector2 &p_screen_point, Eye p_eye = EYE_CENTER) const;
	Vector3 project_stereo_position(const Vector2 &p_screen_point, float p_z_depth, Eye p_eye = EYE_CENTER) const;
	Vector2 unproject_stereo_position(const Vector3 &p_world_point, Eye p_eye = EYE_CENTER) const;
	bool is_stereo_position_behind(const Vector3 &p_world_point, Eye p_eye = EYE_CENTER) const;
	// The eye's pose in the world (identity basis: views look down -Z).
	Transform3D get_eye_transform(Eye p_eye = EYE_CENTER) const;
	// The size of the space those screen points are in (C++ only).
	Vector2 get_screen_size() const;
	// The part of that space the frustums frame (C++ only): the display zone
	// while this rig renders one, else the whole screen.
	Rect2 get_view_canvas() const;

protected:
	static void _bind_methods();
	void _notification(int p_what);

	void _validate_property(PropertyInfo &p_property) const;

	// Fills the rig descriptor sent with this frame's xrLocateViews.
	virtual void fill_rig(dxr::RigParams &r_rig) const {}
	// The plain camera (DisplayXR not running, the editor preview), in the
	// node's space: one eye and its window, for a viewport of p_aspect
	// (width / height; the height is what the rig frames).
	virtual void get_plain_frustum(float p_aspect, dxr::EyeFrustum &r_frustum) const = 0;
	// The rig's framing changed: the plain camera follows (the views follow
	// on the next frame).
	void rig_changed();
	void restart_after_fall_back();

	bool auto_start = true;
	bool restart_on_focus = true;
	// This rig was current when the plugin's own session fell back to 2D: it
	// starts DisplayXR again when the window gets the focus back.
	bool restart_pending = false;
	float ipd_factor = 1.0f;
	float parallax_factor = 1.0f;

private:
	struct PickHit {
		ObjectID object;
		Vector3 position;
		Vector3 normal;
		int shape = 0;
	};

	friend class DisplayXRPickInput;

	// The plain camera's projection (Camera3D's own state, so its gizmo and
	// queries agree) and, for an eye off the node, the rendering server's
	// camera transform.
	void update_plain_camera();
	// The plain camera's projection on the rendering server's camera, also
	// where Camera3D's own state did not change.
	void set_server_projection();
	// A SubViewport's view count back to the one it had before XR.
	void restore_view_count(Viewport *p_viewport) const;
	void apply_plain_eye();
	// While DisplayXR renders through this rig: the rendering server's camera
	// at the views' render origin (dxr::FrameViews::render_origin()), the
	// frame the offsets Godot got are relative to.
	void apply_view_origin();
	// Follows the session: binds the node to the tracker DisplayXR's views
	// come with, or back to a plain camera.
	void process_rig();
	void attach(const DisplayXRInterface *p_xr);
	void detach();
	void update_container_drawing();
	void show_container_drawing();
	void on_container_visibility_changed();
	void push_rig(DisplayXRInterface *p_xr) const;
	// The frustum of p_eye this frame in the node's space: the located views
	// while this rig renders them, else the plain camera's.
	bool get_frustum(Eye p_eye, dxr::EyeFrustum &r_frustum) const;
	Transform3D get_eye_world_transform(const dxr::EyeFrustum &p_frustum) const;

	// Stereo object picking: replaces the viewport's physics object picking
	// while this rig is current and the viewport had it on.
	bool needs_stereo_picking() const;
	void update_picking_takeover();
	void release_picking();
	void queue_pick_event(const Ref<InputEvent> &p_event);
	void process_picking();
	bool pick(const Vector2 &p_screen_point, PickHit &r_hit);
	void set_hovered(CollisionObject3D *p_object);
	// p_event null: the passive hover motion, sent only when something moved.
	void send_input_event(CollisionObject3D *p_object, const Ref<InputEvent> &p_event, const PickHit &p_hit, const Vector2 &p_position);

	bool xr_active = false;
	// This rig turned on its viewport's XR mode (start()) and turns it off.
	bool enabled_viewport_xr = false;
	int viewport_view_count = 1; // a SubViewport's view count before XR
	// The SubViewportContainer whose drawing this rig hides while its
	// SubViewport renders the views (update_container_drawing()).
	ObjectID hidden_container;
	// The plain eye relative to the node, and whether the rendering server's
	// camera transform carries it.
	Transform3D plain_eye;
	bool plain_eye_applied = false;
	// The rendering server's camera carries a view origin.
	bool view_origin_applied = false;

	bool stereo_object_picking = true;
	bool picking_taken = false;
	ObjectID pick_input; // the DisplayXRPickInput node feeding this rig
	std::vector<Ref<InputEvent>> pick_events;
	Ref<PhysicsRayQueryParameters3D> ray_query;
	Ref<PhysicsIntersectRayResult3D> ray_result;
	TypedArray<RID> ray_excluded; // bodies with input_ray_pickable off, this ray
	ObjectID hovered;
	ObjectID captured; // capture_input_on_drag: gets the events until the left button is released
	// The last input_event sent, to skip passive hovers where nothing moved.
	ObjectID last_event_object;
	Transform3D last_event_object_transform;
	Transform3D last_event_camera_transform;
};

// Feeds a rig's stereo object picking: the viewport's unhandled mouse and
// touch input (as its first child, it gets them after every other node, as
// the viewport's own picking does), and a physics-frame tick. Internal: never
// saved, not shown in the scene tree.
class DisplayXRPickInput : public Node {
	GDCLASS(DisplayXRPickInput, Node);

public:
	void _unhandled_input(const Ref<InputEvent> &p_event) override;
	void _physics_process(double p_delta) override;

	ObjectID rig;

protected:
	static void _bind_methods() {}
};

class DisplayXRCamera : public DisplayXRRig {
	GDCLASS(DisplayXRCamera, DisplayXRRig);

public:
	void set_convergence_distance(float p_value);
	float get_convergence_distance() const { return convergence_distance; }
	void set_vertical_fov(float p_degrees);
	float get_vertical_fov() const { return vertical_fov; }
	void set_scale_depth_with_convergence(bool p_enabled);
	bool get_scale_depth_with_convergence() const { return scale_depth_with_convergence; }

protected:
	static void _bind_methods();
	void fill_rig(dxr::RigParams &r_rig) const override;
	void get_plain_frustum(float p_aspect, dxr::EyeFrustum &r_frustum) const override;

private:
	float convergence_distance = 1.0f; // world units; 0 = infinity
	float vertical_fov = 60.0f; // degrees
	// On by default, as in the Unity and Unreal plugins.
	bool scale_depth_with_convergence = true;
};

class DisplayXRDisplay : public DisplayXRRig {
	GDCLASS(DisplayXRDisplay, DisplayXRRig);

public:
	void set_virtual_display_height(float p_value);
	float get_virtual_display_height() const { return virtual_display_height; }
	void set_perspective_factor(float p_value);
	float get_perspective_factor() const { return perspective_factor; }

	// The virtual display's height in world units (the physical height when
	// virtual_display_height is 0), and the nominal viewer relative to the
	// node, in world units (perspective_factor applied).
	float get_effective_display_height() const;
	Vector3 get_nominal_viewer() const;

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;
	void fill_rig(dxr::RigParams &r_rig) const override;
	// From the nominal viewer, through the virtual display: what the display
	// shows to a viewer at the nominal position.
	void get_plain_frustum(float p_aspect, dxr::EyeFrustum &r_frustum) const override;

private:
	float virtual_display_height = 0.0f; // world units; 0 = the physical height
	float perspective_factor = 1.0f;
};

} // namespace godot

VARIANT_ENUM_CAST(DisplayXRRig::Eye);
