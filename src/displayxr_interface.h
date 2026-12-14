// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRInterface: Godot's XR interface for DisplayXR 3D displays.
//
// Where each OpenXR call happens in Godot's frame (single-threaded renderer):
//
//   XRServer process   _process()            poll events, xrWaitFrame, xrLocateViews
//   scene process      XRCamera3D            reads _get_camera_offsets/_projections
//   draw: pre_render   _pre_render()         xrBeginFrame
//         viewport     _pre_draw_viewport()  acquire swapchain image -> color target
//         ...Godot renders into the runtime's image and submits...
//   end_frame          _end_frame()          release image, xrEndFrame (weave)
//
// See docs/Architecture.md.

#pragma once

#include "dxr_overlay_win32.h"
#include "dxr_runtime.h"
#include "dxr_session.h"
#include "dxr_swapchain_d3d12.h"

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/xr_interface_extension.hpp>
#include <godot_cpp/classes/xr_positional_tracker.hpp>
#include <godot_cpp/variant/typed_array.hpp>

namespace godot {

class DisplayXRInterface : public XRInterfaceExtension {
	GDCLASS(DisplayXRInterface, XRInterfaceExtension);

public:
	static DisplayXRInterface *get_singleton() { return singleton; }

	DisplayXRInterface();
	~DisplayXRInterface() override;

	// XRInterfaceExtension.
	StringName _get_name() const override;
	uint32_t _get_capabilities() const override;
	bool _is_initialized() const override;
	bool _initialize() override;
	void _uninitialize() override;
	Dictionary _get_system_info() const override;
	XRInterface::TrackingStatus _get_tracking_status() const override;
	PackedStringArray _get_suggested_tracker_names() const override;

	Vector2 _get_render_target_size() override;
	uint32_t _get_view_count() override;
	Transform3D _get_camera_transform() override;
	TypedArray<Projection> _get_camera_projections(const StringName &p_tracker_name, double p_aspect, double p_z_near, double p_z_far) override;
	TypedArray<Transform3D> _get_camera_offsets(const StringName &p_tracker_name) override;

	void _process() override;
	void _pre_render() override;
	bool _pre_draw_viewport(const RID &p_render_target) override;
	void _post_draw_viewport(const RID &p_render_target, const Rect2 &p_screen_rect) override;
	void _end_frame() override;
	RID _get_color_texture() override;

	// Script API.
	bool is_display_3d() const;
	bool request_display_mode(bool p_3d);
	Dictionary get_display_info() const;
	bool is_eye_tracking() const { return eye_tracking; }
	bool is_session_running() const { return session.is_session_running(); }

	// From the rig nodes (DisplayXRCamera / DisplayXRDisplay), once per frame.
	void set_rig(const dxr::RigParams &p_rig) { rig = p_rig; }

	static void register_project_settings();
	// Read at the CORE level, before Godot creates its window.
	static constexpr const char *SETTING_PER_MONITOR_DPI = "displayxr/window/per_monitor_dpi_aware";

protected:
	static void _bind_methods();

private:
	static DisplayXRInterface *singleton;

	bool check_renderer() const;
	void place_window_on_display();
	void update_render_target(bool p_force);
	bool recreate_swapchain(uint32_t p_width, uint32_t p_height, uint32_t p_layers);
	void handle_events();
	// Godot's vsync off while the session runs (xrWaitFrame paces the loop),
	// back to what it was otherwise.
	void set_vsync_for_session(bool p_running);
	void fall_back_to_2d(const char *p_why);
	void teardown();

	dxr::Runtime runtime;
	dxr::Session session;
	dxr::OverlayWindow overlay;
	dxr::SwapchainD3D12 swapchain;

	RenderingDevice *rd = nullptr;
	ID3D12Device *d3d_device = nullptr;
	ID3D12CommandQueue *d3d_queue = nullptr;

	Ref<XRPositionalTracker> head_tracker;

	bool initialized = false;
	bool vsync_changed = false;
	DisplayServer::VSyncMode previous_vsync = DisplayServer::VSYNC_ENABLED;
	// When the runtime stopped the session (ticks, ms), -1 while it runs.
	int64_t stopped_since_ms = -1;
	// The panel's desktop rect the window was last placed for. Not an all-zero
	// rect: an older runtime reports the primary monitor as origin (0, 0).
	static inline const Rect2i NOT_PLACED = Rect2i(0, 0, -1, -1);
	Rect2i window_placed = NOT_PLACED;

	// Render target. Recreated when the window size or the mode changes.
	Size2i render_size = Size2i(0, 0);
	uint32_t view_count = 2;
	Size2i wanted_size = Size2i(0, 0);
	uint32_t wanted_views = 2;
	int wanted_frames = 0;
	int display_info_poll_frames = 0;

	// This frame.
	dxr::RigParams rig;
	dxr::LocatedView views[2];
	bool have_views = false;
	bool eye_tracking = false;
	bool rendered = false;

	// For the log.
	int64_t frames_submitted = 0;
	int64_t frames_empty = 0;
};

} // namespace godot
