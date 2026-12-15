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
// offset and off-axis projection. When DisplayXR cannot start (no runtime,
// wrong renderer), the node renders as a normal 2D camera.

#pragma once

#include "dxr_session.h"

#include <godot_cpp/classes/xr_camera3d.hpp>

namespace godot {

class DisplayXRInterface;

class DisplayXRRig : public XRCamera3D {
	GDCLASS(DisplayXRRig, XRCamera3D);

public:
	void _ready() override;
	void _process(double p_delta) override;

	void set_auto_start(bool p_enabled) { auto_start = p_enabled; }
	bool get_auto_start() const { return auto_start; }
	void set_ipd_factor(float p_value) { ipd_factor = p_value; }
	float get_ipd_factor() const { return ipd_factor; }
	void set_parallax_factor(float p_value) { parallax_factor = p_value; }
	float get_parallax_factor() const { return parallax_factor; }

	// Starts DisplayXR and switches the viewport to XR. Returns false (and
	// leaves a 2D camera) when it cannot start.
	bool start();

protected:
	static void _bind_methods();

	// Fill the rig descriptor sent with this frame's xrLocateViews.
	virtual void fill_rig(dxr::RigParams &r_rig) const {}
	// Vertical FOV (degrees) to use as a plain 2D camera.
	virtual float get_fallback_fov() const { return 60.0f; }

	bool auto_start = true;
	float ipd_factor = 1.0f;
	float parallax_factor = 1.0f;

private:
	void apply_fallback_projection();
	void push_rig(DisplayXRInterface *p_xr) const;

	bool xr_active = false;
	// This rig turned on its viewport's XR mode (start()) and turns it off.
	bool enabled_viewport_xr = false;
};

class DisplayXRCamera : public DisplayXRRig {
	GDCLASS(DisplayXRCamera, DisplayXRRig);

public:
	void set_convergence_distance(float p_value);
	float get_convergence_distance() const { return convergence_distance; }
	void set_vertical_fov(float p_degrees);
	float get_vertical_fov() const { return vertical_fov; }
	void set_scale_depth_with_convergence(bool p_enabled) { scale_depth_with_convergence = p_enabled; }
	bool get_scale_depth_with_convergence() const { return scale_depth_with_convergence; }

protected:
	static void _bind_methods();
	void fill_rig(dxr::RigParams &r_rig) const override;
	float get_fallback_fov() const override { return vertical_fov; }

private:
	float convergence_distance = 1.0f; // world units; 0 = infinity
	float vertical_fov = 60.0f; // degrees
	bool scale_depth_with_convergence = false;
};

class DisplayXRDisplay : public DisplayXRRig {
	GDCLASS(DisplayXRDisplay, DisplayXRRig);

public:
	void set_virtual_display_height(float p_value) { virtual_display_height = p_value; }
	float get_virtual_display_height() const { return virtual_display_height; }
	void set_perspective_factor(float p_value) { perspective_factor = p_value; }
	float get_perspective_factor() const { return perspective_factor; }

protected:
	static void _bind_methods();
	void fill_rig(dxr::RigParams &r_rig) const override;
	float get_fallback_fov() const override;

private:
	float virtual_display_height = 0.0f; // world units; 0 = the physical height
	float perspective_factor = 1.0f;
};

} // namespace godot
