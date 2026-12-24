// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// DisplayXRInterface: Godot's XR interface for DisplayXR 3D displays, and the
// script API (DisplayXRInterface.get_singleton()).
//
// Where each OpenXR call happens in Godot's frame on the plugin's own session
// (single-threaded renderer):
//
//   XRServer process   _process()            poll events, xrWaitFrame, xrLocateViews
//   scene process      XRCamera3D            reads _get_camera_offsets/_projections
//   draw: pre_render   _pre_render()         xrBeginFrame
//         viewport     _pre_draw_viewport()  acquire swapchain image -> color target
//         ...Godot renders into the runtime's image and submits...
//   end_frame          _end_frame()          release image, xrEndFrame (weave)
//
// On Godot's OpenXR module, DisplayXROpenXRExtension follows Godot's frame and
// this class only serves the script API. See docs/Architecture.md.

#pragma once

#include "displayxr_features.h"
#include "displayxr_input.h"
#include "dxr_mode_switch.h"
#include "dxr_overlay_window.h"
#include "dxr_runtime.h"
#include "dxr_session.h"
#include "dxr_swapchain_d3d12.h"
#include "dxr_views.h"
#include "dxr_window_layers.h"

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/xr_interface_extension.hpp>
#include <godot_cpp/classes/xr_positional_tracker.hpp>
#include <godot_cpp/variant/typed_array.hpp>

namespace godot {

class DisplayXROpenXRExtension;
class DisplayXRWindowUI;
class Viewport;

class DisplayXRInterface : public XRInterfaceExtension {
	GDCLASS(DisplayXRInterface, XRInterfaceExtension);

public:
	enum EyeTrackingMode {
		// The runtime handles tracking loss (grace period, return to the
		// nominal viewer).
		EYE_TRACKING_MANAGED = 0,
		// Unfiltered eyes; the app handles tracking loss (eye_tracking_changed).
		EYE_TRACKING_MANUAL = 1,
	};

	// Why a 2D/3D request was not applied (XrDisplayModeDenialReasonDXR).
	enum ModeRequestDenial {
		DENIED_UNKNOWN = 0,
		DENIED_WORKSPACE_OWNS_MODE = 1,
		DENIED_NOT_FOCUSED = 2,
		DENIED_NO_DISPLAY_PROCESSOR = 3,
		DENIED_BY_DISPLAY = 4,
		DENIED_RELAY_OWNS_MODE = 5,
		DENIED_TOO_FEW_VIEWS = 6,
		// Deferred, not lost: the runtime applies it when the window shows.
		DENIED_WINDOW_HIDDEN = 7,
	};

	static DisplayXRInterface *get_singleton() { return singleton; }
	// For scripts: the one interface, also while DisplayXR is not running.
	static Ref<DisplayXRInterface> get_singleton_ref() { return Ref<DisplayXRInterface>(singleton); }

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
	// Hands and controllers on the plugin's own session (DisplayXRInput).
	void _trigger_haptic_pulse(const String &p_action_name, const StringName &p_tracker_name, double p_frequency, double p_amplitude, double p_duration_sec, double p_delay_sec) override;

	// Script API.
	static bool is_runtime_available();
	// The plugin's version (VERSION in the repository), e.g. "0.1.0".
	static String get_plugin_version();
	bool is_session_running() const;
	// Calls p_callable now if the session runs, else once it starts.
	void call_when_running(const Callable &p_callable);
	bool is_display_3d() const;
	// Smooth by default: the disparity ramps out before 2D and in after 3D
	// (mode_switch_seconds, 0 = at once).
	bool request_display_mode(bool p_3d);
	bool is_mode_switching() const { return mode_switch.is_active(); }
	void set_mode_switch_seconds(float p_seconds) { mode_switch.configure(p_seconds); }
	float get_mode_switch_seconds() const { return mode_switch.get_seconds(); }
	Dictionary get_display_info() const;
	// The runtime presents into the game window, not into a window of its own.
	bool shows_in_game_window() const;
	// The game window is minimized (what Godot knows of it): it cannot draw.
	static bool is_game_window_minimized();
	// Puts the game's V-Sync back once the Wayland sub-surface no longer
	// covers the game window, if the session's end left it for then.
	void restore_vsync_if_uncovered();
	bool is_eye_tracking() const { return active_views().is_tracking(); }
	EyeTrackingMode get_eye_tracking_mode() const;
	bool request_eye_tracking_mode(EyeTrackingMode p_mode);
	PackedVector3Array get_eye_positions() const { return active_views().eye_positions(); }
	Vector3 get_viewer_position() const;
	PackedVector3Array get_physical_eye_positions() const { return active_views().physical_eye_positions(); }
	// Default prefix: <Pictures>/DisplayXR/<app name>-<N>, numbered after the
	// captures already there (as the Unity and Unreal plugins name them).
	Dictionary capture_atlas(const String &p_path_prefix = String(), bool p_projection_only = true);

	// From the rig nodes (DisplayXRCamera / DisplayXRDisplay), once per frame.
	void set_rig(const dxr::RigParams &p_rig);
	// After XR is turned off on p_viewport (which drops Godot's XR image
	// override): Godot rebuilds a render target only when the server-side
	// size or view count changes, and Viewport.set_use_xr(false) has already
	// set the server's view count to one, so at an unchanged size the target
	// keeps the views' layers and the plain view renders nothing. Emptying
	// the server-side size and setting it again at the viewport's size, with
	// one view, rebuilds it.
	static void rebuild_render_target(Viewport *p_viewport);
	// From a rig before it starts the interface: the viewport it renders in.
	// Another than the root (a SubViewport or a Window) is not reached by the
	// root viewport's 3D scale (keep_2d_size). find_xr_viewport() looks there
	// first, so a rig's viewport is never searched for.
	void set_rig_viewport(const Viewport *p_viewport, bool p_is_root) {
		rig_in_subviewport = !p_is_root;
		rig_viewport = p_viewport && !p_is_root ? ObjectID(p_viewport->get_instance_id()) : ObjectID();
	}
	// What the runtime says about the display (zero sizes until it knows).
	const dxr::DisplayInfo &get_native_display_info() const { return active_session().get_display_info(); }
	// This frame's views (relative to the rig node), on either path.
	const dxr::FrameViews &get_frame_views() const { return active_views(); }

	// True when DisplayXR runs on Godot's OpenXR module (any renderer) rather
	// than on the plugin's own D3D12 session.
	bool is_openxr_module() const { return openxr_module; }
	// True after the plugin's own session fell back to 2D because the runtime
	// stopped or lost it (not after uninitialize() or a failed start), until
	// DisplayXR starts or is stopped again.
	bool did_session_fall_back() const { return session_fell_back; }

	// DisplayXRWindowUI nodes register while in the tree; their canvases are
	// drawn as window layers while are_window_layers_active().
	void add_window_ui(DisplayXRWindowUI *p_ui);
	void remove_window_ui(DisplayXRWindowUI *p_ui);
	bool are_window_layers_active() const;
	// This frame's window layers, bottom first.
	void collect_window_layers(std::vector<dxr::WindowLayerSource> &r_sources) const;
	// Whether the post-draw hook of this XR viewport (by render target) copies
	// the window layers. While the main viewport draws XR, its hook: Godot
	// draws it after every SubViewport, so the layers show this frame's
	// window UI. Otherwise (a rig in a SubViewport) the first XR viewport's
	// hook of the frame; a window UI SubViewport that Godot draws after that
	// viewport shows one frame late, which is accepted.
	bool is_window_layers_target(const RID &p_render_target) const {
		return !window_layers_target.is_valid() || p_render_target == window_layers_target;
	}

	// --- Depth-aware cursor, display zone, Local2D (displayxr_interface_features.cpp).
	enum CursorDepthSource {
		CURSOR_DEPTH_SOURCE_AUTO = DisplayXRFeatures::CURSOR_SOURCE_AUTO,
		CURSOR_DEPTH_SOURCE_MEASURED = DisplayXRFeatures::CURSOR_SOURCE_MEASURED,
		CURSOR_DEPTH_SOURCE_PHYSICS = DisplayXRFeatures::CURSOR_SOURCE_PHYSICS,
	};
	enum CursorDepthState {
		CURSOR_DEPTH_OFF = DisplayXRFeatures::CURSOR_OFF,
		CURSOR_DEPTH_UNSUPPORTED = DisplayXRFeatures::CURSOR_UNSUPPORTED,
		CURSOR_DEPTH_IDLE = DisplayXRFeatures::CURSOR_IDLE,
		CURSOR_DEPTH_ON_GLASS = DisplayXRFeatures::CURSOR_ON_GLASS,
		CURSOR_DEPTH_LIFTED = DisplayXRFeatures::CURSOR_LIFTED,
	};
	void set_cursor_depth_enabled(bool p_enabled);
	bool is_cursor_depth_enabled() const;
	void set_cursor_depth_source(CursorDepthSource p_source);
	CursorDepthSource get_cursor_depth_source() const;
	void set_cursor_depth_hit_point(const Vector3 &p_world_point);
	void clear_cursor_depth_hit_point();
	PackedVector3Array get_cursor_depth_footprint_rays() const;
	CursorDepthState get_cursor_depth_state() const;
	void set_display_zone(const Rect2 &p_rect, float p_feather = 0.0f);
	void clear_display_zone();
	Rect2 get_display_zone() const;
	bool is_display_zone_active() const;
	// The part of the main viewport the 3D views fill: the zone while one is
	// active (for the rig's stereo picking). False: the whole viewport.
	bool get_view_canvas(Rect2 &r_rect) const;
	// DisplayXRLocal2D layers can be drawn.
	bool are_local_2d_layers_active() const;
	// ---

	// Moves the game window to the 3D display and makes it fullscreen, as the
	// project settings say, when the display's desktop position differs from
	// r_placed (the one last acted on; updated).
	static void place_window_on_display(const dxr::DisplayInfo &p_info, Rect2i &r_placed);

	static void register_project_settings();
	// Read at the CORE level, before Godot creates its window.
	static constexpr const char *SETTING_PER_MONITOR_DPI = "displayxr/window/per_monitor_dpi_aware";

protected:
	static void _bind_methods();

private:
	static DisplayXRInterface *singleton;

	static void bind_feature_methods();
	const DisplayXRFeatures &active_features() const;

	bool check_renderer() const;
	bool initialize_on_openxr_module(DisplayXROpenXRExtension *p_extension);
	// Common to both paths once the session runs.
	void add_rig_tracker(const StringName &p_name);
	void set_vsync_for_session(bool p_running);
	void emit_session_events(const std::vector<dxr::SessionEvent> &p_events);
	void set_eye_tracking_signalled(bool p_tracking);
	void apply_queued_requests();
	// A start while the game already shows in 2D (again after a stop, or from
	// a script): the views begin flat, and update_mode_switch() eases them in.
	void begin_flat_start();
	// Advances the smooth 2D/3D switch (real time) and sends its request.
	void update_mode_switch();
	// Puts the switch's factor into the rig the views are located with.
	void apply_rig();
	// While the main window renders XR, Godot sizes its viewport to the
	// render target without a stretch, but mouse events stay in window
	// pixels. A global canvas transform of window / render target brings
	// them into the viewport's 2D units, which Controls, DisplayXRWindowUI
	// and the rig's screen points use. Put back when XR stops.
	void update_root_canvas(bool p_active);
	// The main viewport's 3D settings in the rendering server; its own
	// properties stay the game's. With keep_2d_size on the own session the
	// 3D scale is the game's own times the mode's view size over the render
	// target, with nearest scaling for a whole factor from Godot's default,
	// and the texture mipmap bias Godot adds for that scale taken back out.
	// In stereo, FSR 1 / MetalFX spatial become bilinear and SMAA FXAA. The
	// game's own values go back when none of that applies.
	void update_root_3d(bool p_active);
	// The main viewport's render target while it draws XR, else none: see
	// is_window_layers_target().
	void update_window_layers_target(bool p_active);
	// Logs the visible CanvasLayers and root-canvas Controls that Godot does
	// not draw into stereo views (not DisplayXRWindowUI).
	void log_plain_ui() const;
	String default_atlas_prefix() const;
	// What the script API reads: the plugin's own session and views, or the
	// ones the OpenXR wrapper follows.
	const DisplayXROpenXRExtension *openxr_extension() const;
	const dxr::Session &active_session() const;
	dxr::Session &active_session();
	const dxr::FrameViews &active_views() const;
	Size2i active_render_size() const;
	uint32_t active_view_count() const { return openxr_module ? 2 : view_count; }
	bool is_rig_tracker(const StringName &p_tracker_name) const { return p_tracker_name == rig_tracker_name; }
	void update_render_target(bool p_force);
	bool recreate_swapchain(uint32_t p_width, uint32_t p_height, uint32_t p_layers);
	void handle_events();
	void fall_back_to_2d(const char *p_why);
	void teardown();

	dxr::Runtime runtime;
	dxr::Session session;
	dxr::OverlayWindow overlay;
	dxr::SwapchainD3D12 swapchain;
	dxr::WindowLayers window_layers;
	DisplayXRInput input; // hands and controllers (own session only)
	DisplayXRFeatures features; // depth cursor, display zone, Local2D layers
	std::vector<DisplayXRWindowUI *> window_uis;
	std::vector<dxr::WindowLayerSource> layer_sources; // reused each frame
	std::vector<const XrCompositionLayerBaseHeader *> frame_layers; // reused each frame
	std::vector<dxr::SessionEvent> events; // reused each frame

	RenderingDevice *rd = nullptr;
	ID3D12Device *d3d_device = nullptr;
	ID3D12CommandQueue *d3d_queue = nullptr;

	StringName rig_tracker_name;
	Ref<XRPositionalTracker> rig_tracker;

	bool initialized = false;
	bool openxr_module = false;
	bool vsync_changed = false;
	bool vsync_for_wayland_weave = false; // changed for the Wayland sub-surface
	bool vsync_restore_deferred = false; // the session ended while the sub-surface covered the window
	int vsync_mailbox_frames = 0; // frames mailbox has held since it was set
	bool vsync_mailbox_held = false; // it held once in this session: the driver has it
	int vsync_retries = 0; // times it was set again before it ever held
	bool vsync_game_enabled = false; // V-Sync on was seen then: the game's choice if mailbox holds now
	void keep_wayland_vsync();
	DisplayServer::VSyncMode previous_vsync = DisplayServer::VSYNC_ENABLED;
	Rect2i window_placed = dxr::WINDOW_NOT_PLACED;
	// When the runtime stopped the plugin's own session (ticks, ms), -1 while
	// it runs. Stopped for too long: back to 2D.
	int64_t stopped_since_ms = -1;
	bool session_fell_back = false;

	// Requests made before the session runs, applied when it starts (-1 none).
	int queued_display_mode = -1;

	// The smooth 2D/3D switch: its factor scales the rig's ipd. The mode
	// last requested until the runtime reports it (-1 none).
	dxr::ModeSwitch mode_switch;
	uint64_t mode_switch_ticks_usec = 0;
	// Flat since then, before the 3D eases in: the minimized window could draw
	// again, or DisplayXR started over a 2D picture (0: no hold).
	uint64_t restored_usec = 0;
	bool minimized_seen = false;
	int start_hold_frames = 0; // frames until that hold counts, after a start
	int mode_requested = -1;
	bool root_canvas_set = false;
	Transform2D root_canvas_saved; // the root's own global canvas transform
	RID root_render_target; // the main viewport's, looked up once
	RID window_layers_target;
	int queued_eye_tracking_mode = -1;

	// Render target. Recreated when the window size or the mode changes.
	Size2i render_size = Size2i(0, 0);
	// displayxr/rendering/keep_2d_size: the target keeps the window size and
	// the 3D scene renders at the view size, render_scale_3d of it.
	bool keep_2d_size = true;
	bool rig_in_subviewport = false; // the rig's viewport is not the root
	ObjectID rig_viewport; // the rig's viewport when it is not the root
	// Which viewport renders the views: the root, another viewport (the
	// rig's, or the last one found: for a plain XRCamera3D a search without
	// allocations runs at most every VIEWPORT_SCAN_FRAMES frames while none
	// is known), or none yet.
	enum XrViewport {
		XR_VIEWPORT_NONE,
		XR_VIEWPORT_ROOT,
		XR_VIEWPORT_SUB,
	};
	XrViewport find_xr_viewport();
	ObjectID xr_subviewport;
	uint64_t next_viewport_scan = 0;
	static constexpr uint64_t VIEWPORT_SCAN_FRAMES = 30;
	float render_scale_3d = 1.0f;
	bool render_exact_3d = false; // the target is a whole multiple of the view
	struct Root3D {
		float scale = 1.0f; // Viewport.scaling_3d_scale
		Viewport::Scaling3DMode mode = Viewport::SCALING_3D_MODE_BILINEAR;
		float bias = 0.0f; // Viewport.texture_mipmap_bias
		Viewport::ScreenSpaceAA aa = Viewport::SCREEN_SPACE_AA_DISABLED;
		bool operator==(const Root3D &p_other) const {
			return scale == p_other.scale && mode == p_other.mode && bias == p_other.bias && aa == p_other.aa;
		}
	};
	bool root_3d_overridden = false; // the server has the plugin's values
	Root3D root_3d_pushed; // what the plugin last set in the server
	Root3D root_3d_game_seen; // the game's values at that time
	uint32_t root_3d_generation = 0;
	bool upscaler_replaced_logged = false; // once per session
	bool smaa_replaced_logged = false; // once per session
	// Viewport.scaling_3d_scale's range.
	static constexpr float MIN_SCALE_3D = 0.1f;
	static constexpr float MAX_SCALE_3D = 2.0f;
	uint32_t view_count = 2;
	Size2i wanted_size = Size2i(0, 0);
	uint32_t wanted_views = 2;
	int wanted_frames = 0;
	// The last size the runtime refused a swapchain for; not retried until
	// the wanted size changes.
	Size2i failed_size = Size2i(0, 0);
	uint32_t failed_views = 0;

	// This frame.
	dxr::RigParams rig_unscaled; // as set_rig() got it
	dxr::RigParams rig; // with the 2D/3D switch's factor in it
	float rig_factor = 1.0f; // that factor
	dxr::FrameViews frame_views;
	bool rendered = false;
	bool signalled_eye_tracking = false;
	bool plain_ui_checked = false; // log_plain_ui() ran this session

	// get_display_info(), rebuilt when what it reports changes.
	mutable Dictionary display_info_cache;
	mutable uint64_t display_info_key = 0;
	mutable uint32_t display_info_root_3d = 0; // root_3d_generation of the cache

	// For the log.
	int64_t frames_submitted = 0;
	int64_t frames_empty = 0;
};

} // namespace godot

VARIANT_ENUM_CAST(DisplayXRInterface::EyeTrackingMode);
VARIANT_ENUM_CAST(DisplayXRInterface::ModeRequestDenial);
VARIANT_ENUM_CAST(DisplayXRInterface::CursorDepthSource);
VARIANT_ENUM_CAST(DisplayXRInterface::CursorDepthState);
