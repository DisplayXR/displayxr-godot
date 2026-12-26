// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXROpenXRExtension: DisplayXR on top of Godot's own OpenXR module.
//
// Godot's OpenXR module owns the instance, the session, the swapchains and
// the frame loop, for every renderer it supports (Vulkan, D3D12, OpenGL,
// Metal; desktop and Android). This wrapper adds what DisplayXR needs:
//
//   instance        asks for XR_DXR_display_info, XR_DXR_view_rig, the window
//                   binding extension and (optional) XR_DXR_atlas_capture
//   xrCreateSession chains the child window the runtime presents into
//   xrLocateViews   chains the rig (camera or display), so the views Godot
//                   submits are the rig's
//   each frame      after xrWaitFrame: follows the window size, sets the
//                   render region to the window x the mode's view scale,
//                   locates the views for the rig node
//   events          rendering mode events, turned into the interface's signals
//   layers          DisplayXRWindowUI canvases as window-space layers,
//                   DisplayXRLocal2D canvases as Local2D layers
//   features        the depth-aware cursor and the display zone
//                   (DisplayXRFeatures): the zone on both xrLocateViews and
//                   on the projection layer
//
// The rig node (DisplayXRCamera / DisplayXRDisplay) is an XRCamera3D bound
// to RIG_TRACKER. Godot asks the wrapper for that tracker's views, so the
// node stays where the scene puts it. See docs/Architecture.md.

#pragma once

#include "displayxr_features.h"
#include "dxr_overlay_window.h"
#include "dxr_session.h"
#include "dxr_views.h"
#include "dxr_window_layers.h"

#include <godot_cpp/classes/open_xr_extension_wrapper.hpp>
#include <godot_cpp/classes/open_xr_interface.hpp>
#include <godot_cpp/variant/typed_array.hpp>

#include <vector>

namespace godot {

class DisplayXROpenXRExtension : public OpenXRExtensionWrapper {
	GDCLASS(DisplayXROpenXRExtension, OpenXRExtensionWrapper);

public:
	// The tracker the rig node binds to on this path.
	static constexpr const char *RIG_TRACKER = "/displayxr/rig";

	static DisplayXROpenXRExtension *get_singleton() { return singleton; }

	DisplayXROpenXRExtension();
	~DisplayXROpenXRExtension() override;

	// OpenXRExtensionWrapper.
	Dictionary _get_requested_extensions(uint64_t p_xr_version) override;
	void _on_instance_created(uint64_t p_instance) override;
	void _on_instance_destroyed() override;
	uint64_t _set_session_create_and_get_next_pointer(void *p_next_pointer) override;
	void _on_session_created(uint64_t p_session) override;
	void _on_session_destroyed() override;
	void _on_process() override;
	void _on_pre_render() override;
	void _on_post_draw_viewport(const RID &p_render_target) override;
	int32_t _get_composition_layer_count() override;
	uint64_t _get_composition_layer(int32_t p_index) override;
	int32_t _get_composition_layer_order(int32_t p_index) override;
	uint64_t _set_view_locate_info_and_get_next_pointer(void *p_next_pointer) override;
	uint64_t _set_projection_layer_and_get_next_pointer(void *p_next_pointer) override;
	void _on_state_ready() override;
	void _on_state_stopping() override;
	void _on_state_loss_pending() override;
	bool _on_event_polled(const void *p_event) override;
	TypedArray<Projection> _get_camera_projections(const StringName &p_tracker_name, double p_aspect, double p_z_near, double p_z_far) override;
	TypedArray<Transform3D> _get_camera_offsets(const StringName &p_tracker_name) override;

	// For DisplayXRInterface, which stays the script-facing interface.
	bool is_active() const;
	// Active, and DisplayXRInterface runs on it: only then does the wrapper
	// change Godot's frames (rig, zone, cursor, layers, window placement).
	bool is_in_use() const;
	// DisplayXRInterface started on Godot's session: the child window shows,
	// and the runtime presents into it.
	void interface_started();
	// DisplayXRInterface stopped: the runtime draws no cursor from now on,
	// and the child window hides. Godot's session goes on, but its frames
	// carry no XR viewport: the runtime would show the last 3D frame over the
	// game's own image. While the session runs, the child hides only once
	// Godot has presented its 2D image (OVERLAY_HIDE_FRAMES); until then the
	// window holds the mirror of the last 3D frame, the left view at the
	// top left.
	void interface_stopped();
	// DisplayXRWindowUI layers can be drawn (window binding on, a renderer
	// the copy supports).
	bool can_draw_window_layers() const { return is_in_use() && window_layers.has_factory(); }
	// DisplayXRLocal2D layers too (XR_DXR_local_3d_zone on the instance).
	bool can_draw_local_2d_layers() const { return can_draw_window_layers() && features.has_local_2d(); }
	const DisplayXRFeatures &get_features() const { return features; }
	dxr::Session &get_session() { return session; }
	const dxr::Session &get_session() const { return session; }
	const dxr::FrameViews &get_views() const { return frame_views; }
	void set_rig(const dxr::RigParams &p_rig) { rig = p_rig; }
	Size2i get_render_size() const { return render_size; }
	// The runtime presents into the game window (a child window or, under
	// Wayland, a sub-surface), not into a window of its own.
	bool shows_in_game_window() const { return overlay.exists(); }
	bool shows_in_wayland_window() const { return overlay.is_wayland(); }
#if defined(__linux__) && !defined(__ANDROID__)
	// The Wayland sub-surface's last frame may still cover the game window.
	bool wayland_covers_window() const { return overlay.wayland_covers_window(); }
	// Under Wayland: whether the game window is on the 3D display, and on no
	// other monitor (the one output the sub-surface is on has the panel's
	// pixel size).
	enum class WaylandPlace { UNKNOWN, ON_PANEL, ELSEWHERE };
	WaylandPlace get_wayland_place(const dxr::DisplayInfo &p_info) const;
#endif
	// Events since the last call (the interface turns them into signals).
	void take_events(std::vector<dxr::SessionEvent> &r_events);

protected:
	static void _bind_methods() {}

private:
	// features.begin_frame() once a frame, from whichever hook runs first.
	void begin_features_frame();
	uint64_t features_frame = UINT64_MAX;

	static DisplayXROpenXRExtension *singleton;

	void update_render_region();
	void start_window_layers();
	void pick_window_layer_format();
	void stop_window_layers();
	void fit_swapchain(int32_t p_window_w, int32_t p_window_h);

	// Set by Godot when it enables each extension on the instance.
	bool ext_display_info = false;
	bool ext_view_rig = false;
	bool ext_window_binding = false;
	bool ext_atlas_capture = false;
	bool ext_cursor_depth = false;
	bool ext_local_3d_zone = false;
	bool ext_display_zones = false;
	DisplayXRFeatures::Extensions feature_extensions; // with versions, at session creation

	StringName rig_tracker;
	dxr::Session session;
	dxr::OverlayWindow overlay;
	// Frames left before the child window hides after interface_stopped();
	// 0 = nothing pending. The frame that stops draws the 2D image and
	// presents it at its end; one more frame lets it reach the screen.
	static constexpr int OVERLAY_HIDE_FRAMES = 2;
	int overlay_hide_frames = 0;
	void hide_overlay_now();
	void show_overlay();
	void uncover_overlay();
	void locate_frame(); // this frame's render region and views
	void locate_late(); // the same, when the camera asks in the frame DisplayXR started in
	bool located_late = false;
	// The child window shows covered since interface_started(), until Godot
	// has submitted the first frames with an XR viewport in them.
	bool overlay_covered = false;
	bool covered_child_shown = false; // show_covered(): the runtime presents into it meanwhile
	int covered_frames = 0; // of those, still to come before the last one
	bool xr_viewport_drawn = false; // in this frame, with views Godot submits too
	// Meanwhile the game window keeps its last 2D image.
	bool game_window_held = false;
	void hold_game_window();
	void release_game_window();
#if defined(_WIN32)
	XrWin32WindowBindingCreateInfoDXR window_binding = {};
#elif defined(__linux__) && !defined(__ANDROID__)
	XrXlibWindowBindingCreateInfoDXR window_binding = {};
	// Under Wayland: the game window's sub-surface (dxr_overlay_wayland.cpp).
	// Spec 2 chains the surface's size, which the weave needs to be 1:1.
	static constexpr uint32_t WAYLAND_BINDING_MIN_SPEC = 2;
	bool ext_wayland_binding = false;
	uint32_t wayland_binding_spec = 0;
	uint64_t session_serial = 0; // counts the sessions created
	uint64_t wayland_drop_serial = 0; // the session the sub-surface goes after
	void schedule_wayland_weave_drop();
	void drop_wayland_weave();
	// After a hide of the shown sub-surface: watched until it no longer
	// covers the game window. After a loss, the time the runtime gets to
	// present its one pixel, since the hide or its last frame, before it is
	// unmapped.
	static constexpr uint64_t WAYLAND_LOSS_UNMAP_USEC = 1000000;
	uint64_t wayland_watch_since = 0; // Time ticks, usec
	uint64_t wayland_watch_serial = 0;
	bool wayland_watching = false;
	// A runtime that presents nothing for frames without layers (one with no
	// repaint thread) never takes the hide: the plugin commits it then, once.
	static constexpr uint64_t WAYLAND_HIDE_COMMIT_USEC = 300000;
	uint64_t wayland_hide_since = 0; // Time ticks, usec
	bool wayland_hide_committed = false;
	void watch_wayland_hide();
	void check_wayland_hide();
	bool wayland_lens_off = false; // turned off with the hide
	void set_wayland_lens(bool p_on);
	// "the runtime presents at" is said once the size has held a while (not
	// every frame of a resize).
	static constexpr int WAYLAND_LOG_QUIET_FRAMES = 30;
	int wayland_log_quiet = -1; // frames since the last change; -1 = said
	XrWaylandSurfaceBindingCreateInfoDXR wayland_binding = {};
	XrWaylandSurfaceGeometryDXR wayland_geometry = {};
	PFN_xrSetWaylandSurfaceGeometryDXR set_wayland_geometry = nullptr;
	bool wayland_geometry_failed = false; // said once
	uint32_t wayland_refresh_sent = 0; // mHz, 0 = not sent
	void update_wayland_geometry();
#elif defined(__APPLE__)
	XrCocoaWindowBindingCreateInfoDXR window_binding = {};
#endif

	Ref<OpenXRInterface> openxr_interface; // found on the first frame
	dxr::RigParams rig;
	dxr::RigChain godot_locate_chain; // chained on Godot's xrLocateViews
	dxr::FrameViews frame_views;
	DisplayXRFeatures features;
	Size2i render_size = Size2i(0, 0);
#if defined(__linux__) && !defined(__ANDROID__)
	int wayland_shown_frames = 0; // since the sub-surface shows, up to WAYLAND_SETTLE_FRAMES
#endif
	Rect2i window_placed = dxr::WINDOW_NOT_PLACED; // the display position the window was last placed for

	std::vector<dxr::SessionEvent> pending_events;

	dxr::WindowLayers window_layers;
	std::vector<dxr::WindowLayerSource> layer_sources; // reused each frame
	bool layer_provider = false; // registered with Godot's OpenXR module
	bool layer_format_picked = false;
	dxr::GraphicsApi layer_api = dxr::GraphicsApi::VULKAN; // once a factory is set
};

} // namespace godot
