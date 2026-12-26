// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The surface the runtime weaves into under Wayland, for
// XR_DXR_wayland_surface_binding: a sub-surface of the game window, as in the
// Unity plugin. The game window's wl_display and wl_surface come from the
// window capture layer (dxr_wayland.h).
//
// The sub-surface:
//  - sits at the game window's top-left, above it, and is desynchronised, so
//    the runtime's presents show at once, without waiting for Godot's commits;
//  - has an empty input region, so the mouse goes to the game window under it
//    (the keyboard follows the toplevel, Godot's);
//  - has a wp_viewport: its buffer is in device pixels, the size Godot gives
//    its own buffer (Godot 4.8 draws its window 1:1 at a fractional scale,
//    with wp_fractional_scale_v1 and wp_viewporter, as the runtime needs), and
//    the viewport maps it onto the window's logical size, at the window's
//    scale as Godot reports it. The runtime's weave is then 1:1 with the
//    panel when Godot draws at the panel's scale: with wp_fractional_scale_v1
//    (GNOME 44 and later), or at the same integer scale on every monitor.
//    Without it, Godot draws at the largest integer scale of all monitors,
//    and on a lower-scale panel the compositor resamples the weave.
// It stays mapped, and above the game window, while the runtime may present
// into it: hidden, its viewport is one pixel, which applies at the runtime's
// next present (the runtime repaints while its session lives; for one that
// does not, the plugin commits it: commit_wayland_hide()). A surface that
// is unmapped, or fully covered (below an opaque game window), gets no frame
// callbacks from the compositor (Mutter culls it), and a runtime presenting
// into it in FIFO mode would wait for one: Godot would freeze. A hide asks for
// a frame callback, which says the runtime's next present took it. When the
// session is lost and the runtime has neither presented nor run a frame for a
// second after the hide, the sub-surface is unmapped (displayxr_openxr.cpp), so
// its last frame does not stay over the game. Once the session is destroyed,
// nothing presents into it any more and the plugin destroys it, as the Unity
// plugin does. While it is shown it covers the game window's own surface,
// which then gets no frame callbacks either: the plugin sets Godot's V-Sync
// to mailbox for the session (displayxr_interface.cpp).
//
// It lives on Godot's own Wayland connection (a sub-surface must), on a queue
// of its own that only the main thread dispatches, so none of its events
// reach Godot's Wayland thread. libwayland-client is loaded at run time, as
// libX11 is (dxr_overlay_x11.cpp): the core protocol interfaces come from it,
// and the two extension protocols used are spelled out below, so the plugin
// needs no Wayland headers to build and nothing new to load.

#if defined(__linux__) && !defined(__ANDROID__)

#include "dxr_overlay_window.h"

#include "dxr_common.h"
#include "dxr_wayland.h"

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>

namespace dxr {

namespace {

// <wayland-util.h>, field for field.
struct wl_interface;
struct wl_message {
	const char *name;
	const char *signature;
	const wl_interface **types;
};
struct wl_interface {
	const char *name;
	int version;
	int method_count;
	const wl_message *methods;
	int event_count;
	const wl_message *events;
};
struct WlProxy;
struct WlQueue;
struct WlDisplay;

constexpr uint32_t WL_MARSHAL_FLAG_DESTROY = 1;
constexpr uint32_t WL_SHM_FORMAT_ARGB8888 = 0;

struct WaylandClient {
	WlQueue *(*display_create_queue)(WlDisplay *);
	void (*event_queue_destroy)(WlQueue *);
	void *(*proxy_create_wrapper)(void *);
	void (*proxy_wrapper_destroy)(void *);
	void (*proxy_set_queue)(WlProxy *, WlQueue *);
	WlProxy *(*proxy_marshal_flags)(WlProxy *, uint32_t, const wl_interface *, uint32_t, uint32_t, ...);
	int (*proxy_add_listener)(WlProxy *, void (**)(void), void *);
	void (*proxy_destroy)(WlProxy *);
	uint32_t (*proxy_get_version)(WlProxy *);
	int (*display_roundtrip_queue)(WlDisplay *, WlQueue *);
	int (*display_dispatch_queue_pending)(WlDisplay *, WlQueue *);
	int (*display_flush)(WlDisplay *);
};

WaylandClient wl = {};

// The core protocol interfaces are libwayland-client's own (it exports them),
// so every proxy here, the surface the runtime's Vulkan driver presents
// through included, carries the interface the driver would make itself.
struct CoreInterfaces {
	const wl_interface *registry;
	const wl_interface *compositor;
	const wl_interface *surface;
	const wl_interface *region;
	const wl_interface *subcompositor;
	const wl_interface *subsurface;
	const wl_interface *shm;
	const wl_interface *shm_pool;
	const wl_interface *buffer;
	const wl_interface *output;
	const wl_interface *callback;
};
CoreInterfaces core = {};

bool wl_tried = false;
bool wl_loaded = false;

template <typename T>
bool load_symbol(void *p_lib, T &r_function, const char *p_name) {
	r_function = reinterpret_cast<T>(dlsym(p_lib, p_name));
	return r_function != nullptr;
}

bool load_wayland_client() {
	if (wl_tried) {
		return wl_loaded;
	}
	wl_tried = true;
	// Godot under Wayland has loaded it already; this takes the same copy.
	void *lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
	if (!lib) {
		log_warn("Wayland: libwayland-client is not available; the runtime opens its own window.");
		return false;
	}
	// wl_proxy_marshal_flags is from libwayland 1.20 (Ubuntu 22.04 has it).
	wl_loaded = load_symbol(lib, wl.display_create_queue, "wl_display_create_queue") &&
			load_symbol(lib, wl.event_queue_destroy, "wl_event_queue_destroy") &&
			load_symbol(lib, wl.proxy_create_wrapper, "wl_proxy_create_wrapper") &&
			load_symbol(lib, wl.proxy_wrapper_destroy, "wl_proxy_wrapper_destroy") &&
			load_symbol(lib, wl.proxy_set_queue, "wl_proxy_set_queue") &&
			load_symbol(lib, wl.proxy_marshal_flags, "wl_proxy_marshal_flags") &&
			load_symbol(lib, wl.proxy_add_listener, "wl_proxy_add_listener") &&
			load_symbol(lib, wl.proxy_destroy, "wl_proxy_destroy") &&
			load_symbol(lib, wl.proxy_get_version, "wl_proxy_get_version") &&
			load_symbol(lib, wl.display_roundtrip_queue, "wl_display_roundtrip_queue") &&
			load_symbol(lib, wl.display_dispatch_queue_pending, "wl_display_dispatch_queue_pending") &&
			load_symbol(lib, wl.display_flush, "wl_display_flush") &&
			load_symbol(lib, core.registry, "wl_registry_interface") &&
			load_symbol(lib, core.compositor, "wl_compositor_interface") &&
			load_symbol(lib, core.surface, "wl_surface_interface") &&
			load_symbol(lib, core.region, "wl_region_interface") &&
			load_symbol(lib, core.subcompositor, "wl_subcompositor_interface") &&
			load_symbol(lib, core.subsurface, "wl_subsurface_interface") &&
			load_symbol(lib, core.shm, "wl_shm_interface") &&
			load_symbol(lib, core.shm_pool, "wl_shm_pool_interface") &&
			load_symbol(lib, core.buffer, "wl_buffer_interface") &&
			load_symbol(lib, core.output, "wl_output_interface") &&
			load_symbol(lib, core.callback, "wl_callback_interface");
	if (!wl_loaded) {
		log_warn("Wayland: libwayland-client lacks a function the plugin needs (1.20 or newer is); the runtime opens its own window.");
	}
	return wl_loaded;
}

/*
 * The extension protocols (viewporter.xml, fractional-scale-v1.xml), spelled
 * out as wayland-scanner writes them, with no argument type-checked (types all
 * null), which the library allows; a new object gets its interface from the
 * request call.
 */
const wl_interface *no_types[8] = {};

const wl_message viewporter_requests[] = {
	{ "destroy", "", no_types },
	{ "get_viewport", "no", no_types },
};
const wl_interface viewporter_interface = { "wp_viewporter", 1, 2, viewporter_requests, 0, nullptr };

const wl_message viewport_requests[] = {
	{ "destroy", "", no_types },
	{ "set_source", "ffff", no_types },
	{ "set_destination", "ii", no_types },
};
const wl_interface viewport_interface = { "wp_viewport", 1, 3, viewport_requests, 0, nullptr };

const wl_message fractional_manager_requests[] = {
	{ "destroy", "", no_types },
	{ "get_fractional_scale", "no", no_types },
};
const wl_interface fractional_manager_interface = { "wp_fractional_scale_manager_v1", 1, 2, fractional_manager_requests, 0, nullptr };

const wl_message fractional_requests[] = {
	{ "destroy", "", no_types },
};
const wl_message fractional_events[] = {
	{ "preferred_scale", "u", no_types },
};
const wl_interface fractional_interface = { "wp_fractional_scale_v1", 1, 1, fractional_requests, 1, fractional_events };

constexpr uint32_t WL_OUTPUT_MODE_CURRENT = 1;
constexpr int MAX_OUTPUTS = 8;

// An output, bound on our queue for its refresh: the runtime cannot read it
// under Wayland. Our sub-surface's enter events name these proxies (and
// Godot's own, which are not looked at).
struct Output {
	WlProxy *proxy = nullptr;
	uint32_t name = 0; // the registry's
	uint32_t refresh = 0; // mHz, the current mode's
	uint32_t width = 0; // px, the current mode's
	uint32_t height = 0;
	bool entered = false; // the sub-surface is on it
};

/*
 * The weave surface's state: one per process (one game window).
 */
struct Weave {
	WlDisplay *display = nullptr; // Godot's
	WlProxy *parent = nullptr; // the game window's wl_surface (Godot's)
	WlQueue *queue = nullptr;
	WlProxy *display_wrapper = nullptr;
	WlProxy *registry = nullptr;
	WlProxy *compositor = nullptr;
	WlProxy *subcompositor = nullptr;
	WlProxy *viewporter = nullptr;
	WlProxy *fractional_manager = nullptr;
	WlProxy *shm = nullptr;

	WlProxy *surface = nullptr;
	WlProxy *subsurface = nullptr; // for the session
	WlProxy *viewport = nullptr;
	WlProxy *fractional = nullptr;
	WlProxy *probe_buffer = nullptr;
	Output outputs[MAX_OUTPUTS];
	WlProxy *on_output = nullptr; // the output the sub-surface last entered and is still on

	double godot_scale = 0.0; // the game window's, from Godot; 0 = not known
	uint32_t scale120 = 0; // wp_fractional_scale_v1 on ours, in 120ths; 0 = not known
	int32_t logical_width = 0; // the viewport's destination
	int32_t logical_height = 0;
	uint32_t fit_width = 0; // the buffer size and scale the viewport was fitted for
	uint32_t fit_height = 0;
	double fit_scale = 0.0;
	int scale_wait = 0; // frames the scale has differed from fit_scale
	uint32_t scale_from_width = 0; // the buffer size when it started to differ
	uint32_t scale_from_height = 0;
	WlProxy *hide_callback = nullptr; // a frame callback asked for at the hide
	bool hide_landed = false; // the runtime presented since the hide
	bool unmapped = false; // the wl_subsurface is destroyed (after a loss)
	uint32_t device_width = 0; // the buffer size the runtime was last told of
	uint32_t device_height = 0;
	bool hidden = false;
	bool geometry_dirty = false;
	double scale_logged = 0.0;
};

Weave weave;

// A scale change whose buffer size does not change is taken after this many
// frames.
constexpr int SCALE_FALLBACK_FRAMES = 10;

template <typename L>
void add_listener(WlProxy *p_proxy, const L &p_listener, void *p_data = nullptr) {
	wl.proxy_add_listener(p_proxy, (void (**)(void)) & p_listener, p_data);
}

void output_geometry(void *, WlProxy *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t) {}
void output_mode(void *p_data, WlProxy *, uint32_t p_flags, int32_t p_width, int32_t p_height, int32_t p_refresh) {
	if (!(p_flags & WL_OUTPUT_MODE_CURRENT)) {
		return;
	}
	Output *output = static_cast<Output *>(p_data);
	if (p_refresh > 0) {
		output->refresh = (uint32_t)p_refresh;
	}
	if (p_width > 0 && p_height > 0) {
		output->width = (uint32_t)p_width;
		output->height = (uint32_t)p_height;
	}
}
void output_done(void *, WlProxy *) {}
void output_scale(void *, WlProxy *, int32_t) {}

struct OutputListener {
	void (*geometry)(void *, WlProxy *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t);
	void (*mode)(void *, WlProxy *, uint32_t, int32_t, int32_t, int32_t);
	void (*done)(void *, WlProxy *);
	void (*scale)(void *, WlProxy *, int32_t);
};
const OutputListener output_listener = { output_geometry, output_mode, output_done, output_scale };

WlProxy *bind_global(WlProxy *p_registry, uint32_t p_name, const wl_interface *p_interface, uint32_t p_version) {
	return wl.proxy_marshal_flags(p_registry, 0, p_interface, p_version, 0, p_name, p_interface->name, p_version, nullptr);
}

void registry_global(void *, WlProxy *p_registry, uint32_t p_name, const char *p_interface, uint32_t p_version) {
	// wl_compositor at version 4 or lower, as the Unity plugin binds it: the
	// surface the runtime's Vulkan driver presents through is made from it.
	// wl_output at version 2 or lower: mode and done are all it needs.
	if (!std::strcmp(p_interface, "wl_compositor") && !weave.compositor) {
		weave.compositor = bind_global(p_registry, p_name, core.compositor, std::min<uint32_t>(p_version, 4));
	} else if (!std::strcmp(p_interface, "wl_subcompositor") && !weave.subcompositor) {
		weave.subcompositor = bind_global(p_registry, p_name, core.subcompositor, 1);
	} else if (!std::strcmp(p_interface, "wp_viewporter") && !weave.viewporter) {
		weave.viewporter = bind_global(p_registry, p_name, &viewporter_interface, 1);
	} else if (!std::strcmp(p_interface, "wp_fractional_scale_manager_v1") && !weave.fractional_manager) {
		weave.fractional_manager = bind_global(p_registry, p_name, &fractional_manager_interface, 1);
	} else if (!std::strcmp(p_interface, "wl_shm") && !weave.shm) {
		weave.shm = bind_global(p_registry, p_name, core.shm, 1);
	} else if (!std::strcmp(p_interface, "wl_output")) {
		for (Output &output : weave.outputs) {
			if (!output.proxy) {
				output.proxy = bind_global(p_registry, p_name, core.output, std::min<uint32_t>(p_version, 2));
				output.name = p_name;
				output.refresh = 0;
				output.width = 0;
				output.height = 0;
				if (output.proxy) {
					add_listener(output.proxy, output_listener, &output);
				}
				break;
			}
		}
	}
}

// The output the sub-surface is on, after one it was on went: another it is
// still on (a window across two outputs), else none.
void pick_output() {
	weave.on_output = nullptr;
	for (const Output &output : weave.outputs) {
		if (output.proxy && output.entered) {
			weave.on_output = output.proxy;
		}
	}
}

void registry_global_remove(void *, WlProxy *, uint32_t p_name) {
	for (Output &output : weave.outputs) {
		if (output.proxy && output.name == p_name) {
			const bool was_on = weave.on_output == output.proxy;
			// No release request before version 3.
			wl.proxy_destroy(output.proxy);
			output = Output();
			if (was_on) {
				pick_output();
			}
		}
	}
}

struct RegistryListener {
	void (*global)(void *, WlProxy *, uint32_t, const char *, uint32_t);
	void (*global_remove)(void *, WlProxy *, uint32_t);
};
const RegistryListener registry_listener = { registry_global, registry_global_remove };

void surface_enter(void *, WlProxy *, WlProxy *p_output) {
	for (Output &output : weave.outputs) {
		if (output.proxy && output.proxy == p_output) {
			output.entered = true;
			weave.on_output = p_output;
		}
	}
}
void surface_leave(void *, WlProxy *, WlProxy *p_output) {
	for (Output &output : weave.outputs) {
		if (output.proxy && output.proxy == p_output) {
			output.entered = false;
		}
	}
	if (p_output && weave.on_output == p_output) {
		pick_output();
	}
}

struct SurfaceListener {
	void (*enter)(void *, WlProxy *, WlProxy *);
	void (*leave)(void *, WlProxy *, WlProxy *);
};
const SurfaceListener surface_listener = { surface_enter, surface_leave };

void fractional_preferred_scale(void *, WlProxy *, uint32_t p_scale) {
	weave.scale120 = p_scale;
}

struct FractionalListener {
	void (*preferred_scale)(void *, WlProxy *, uint32_t);
};
const FractionalListener fractional_listener = { fractional_preferred_scale };

void destroy_with(WlProxy *&r_proxy, uint32_t p_destroy_opcode) {
	if (r_proxy) {
		wl.proxy_marshal_flags(r_proxy, p_destroy_opcode, nullptr, wl.proxy_get_version(r_proxy), WL_MARSHAL_FLAG_DESTROY);
		r_proxy = nullptr;
	}
}

// The scale the game window is drawn at: Godot's own (its buffer is the
// logical size times it), else the compositor's fractional scale for ours,
// else 1. Godot's is not reachable while the session is made, before its
// DisplayServer is a singleton; sync_to_parent() takes it from the first
// frame on.
double current_scale() {
	if (weave.godot_scale > 0.0) {
		return weave.godot_scale;
	}
	return weave.scale120 ? weave.scale120 / 120.0 : 1.0;
}

void set_destination(int32_t p_width, int32_t p_height) {
	if (p_width != weave.logical_width || p_height != weave.logical_height) {
		weave.logical_width = p_width;
		weave.logical_height = p_height;
		wl.proxy_marshal_flags(weave.viewport, 2, nullptr, 1, 0, p_width, p_height); // set_destination
	}
}

// A 1 x 1 transparent buffer: maps the sub-surface before the session, so the
// compositor tells its scale. From the session on, only the runtime attaches
// and commits on the surface.
WlProxy *make_probe_buffer() {
	if (!weave.shm) {
		return nullptr;
	}
	const int fd = memfd_create("displayxr-godot-probe", MFD_CLOEXEC);
	if (fd < 0) {
		return nullptr;
	}
	if (ftruncate(fd, 4) < 0) { // one zeroed ARGB8888 pixel
		close(fd);
		return nullptr;
	}
	WlProxy *pool = wl.proxy_marshal_flags(weave.shm, 0, core.shm_pool, wl.proxy_get_version(weave.shm), 0, nullptr, fd, 4);
	WlProxy *buffer = pool ? wl.proxy_marshal_flags(pool, 0, core.buffer, wl.proxy_get_version(pool), 0, nullptr, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888) : nullptr;
	destroy_with(pool, 1);
	close(fd);
	return buffer;
}

void make_subsurface() {
	if (weave.subsurface || !weave.surface || !weave.parent) {
		return;
	}
	weave.subsurface = wl.proxy_marshal_flags(weave.subcompositor, 1, core.subsurface, wl.proxy_get_version(weave.subcompositor), 0, nullptr, weave.surface, weave.parent);
	if (!weave.subsurface) {
		return;
	}
	// Position and stacking are the parent's state: they apply at Godot's
	// next commit, which every frame makes.
	wl.proxy_marshal_flags(weave.subsurface, 1, nullptr, 1, 0, 0, 0); // set_position
	wl.proxy_marshal_flags(weave.subsurface, 2, nullptr, 1, 0, weave.parent); // place_above
	wl.proxy_marshal_flags(weave.subsurface, 5, nullptr, 1, 0); // set_desync
}

// Sets the viewport to the window's logical size for the buffer size
// (Godot's, in device pixels) at the current scale, as Godot sets its own:
// logical = round(device / scale). Hidden, it stays one pixel.
void fit_viewport(uint32_t p_device_width, uint32_t p_device_height) {
	if (weave.hidden || !weave.viewport || p_device_width == 0 || p_device_height == 0) {
		return;
	}
	const double scale = current_scale();
	weave.fit_width = p_device_width;
	weave.fit_height = p_device_height;
	weave.fit_scale = scale;
	weave.scale_wait = 0;
	set_destination(std::max<int32_t>(1, (int32_t)std::lround(p_device_width / scale)),
			std::max<int32_t>(1, (int32_t)std::lround(p_device_height / scale)));
}

// The frame callback asked for at a hide: done once a present of the
// runtime's (which carries the request) reached the screen.
void hide_callback_done(void *, WlProxy *p_callback, uint32_t) {
	if (p_callback == weave.hide_callback) {
		weave.hide_landed = true;
		weave.hide_callback = nullptr;
	}
	wl.proxy_destroy(p_callback); // wl_callback has no destroy request
}

struct CallbackListener {
	void (*done)(void *, WlProxy *, uint32_t);
};
const CallbackListener callback_listener = { hide_callback_done };

void forget_hide_callback() {
	if (weave.hide_callback) {
		// The server object stays until it is done; its event then goes to
		// no proxy.
		wl.proxy_destroy(weave.hide_callback);
		weave.hide_callback = nullptr;
	}
	weave.hide_landed = false;
}

// Takes what arrived on the private queue, and Godot's scale for the game
// window (from the first frame on: Godot's DisplayServer is not reachable
// while the session is created).
void take_events_and_scale() {
	wl.display_dispatch_queue_pending(weave.display, weave.queue);
	if (!godot::Engine::get_singleton()->has_singleton("DisplayServer")) {
		return;
	}
	if (godot::DisplayServer *ds = godot::DisplayServer::get_singleton()) {
		const double scale = ds->screen_get_scale(godot::DisplayServer::SCREEN_OF_MAIN_WINDOW);
		if (scale > 0.0) {
			weave.godot_scale = scale;
		}
	}
}

void destroy_weave() {
	if (!weave.display) {
		return;
	}
	forget_hide_callback();
	destroy_with(weave.fractional, 0);
	destroy_with(weave.viewport, 0);
	destroy_with(weave.subsurface, 0);
	destroy_with(weave.surface, 0);
	destroy_with(weave.probe_buffer, 0);
	destroy_with(weave.fractional_manager, 0);
	destroy_with(weave.viewporter, 0);
	destroy_with(weave.subcompositor, 0);
	// wl_compositor, wl_shm (version 1), wl_output (version 2) and
	// wl_registry have no destroy request: the proxies go, the server objects
	// stay until the client goes.
	if (weave.compositor) {
		wl.proxy_destroy(weave.compositor);
	}
	if (weave.shm) {
		wl.proxy_destroy(weave.shm);
	}
	for (Output &output : weave.outputs) {
		if (output.proxy) {
			wl.proxy_destroy(output.proxy);
		}
	}
	if (weave.registry) {
		wl.proxy_destroy(weave.registry);
	}
	if (weave.display_wrapper) {
		wl.proxy_wrapper_destroy(weave.display_wrapper);
	}
	wl.display_flush(weave.display);
	if (weave.queue) {
		wl.event_queue_destroy(weave.queue);
	}
	weave = Weave();
}

} // namespace

bool OverlayWindow::create_in_wayland_window() {
	destroy();
	void *display = nullptr;
	void *parent_surface = nullptr;
	if (!wayland_game_window(display, parent_surface)) {
		if (wayland_window_capture_armed()) {
			log_warn("Wayland: the window capture layer saw no Wayland game window (Godot made no Vulkan Wayland surface while it was on).");
		}
		return false;
	}
	if (!load_wayland_client()) {
		return false;
	}
	weave.display = (WlDisplay *)display;
	weave.parent = (WlProxy *)parent_surface;
	weave.queue = wl.display_create_queue(weave.display);
	weave.display_wrapper = (WlProxy *)wl.proxy_create_wrapper(weave.display);
	if (!weave.queue || !weave.display_wrapper) {
		destroy_weave();
		log_warn("Wayland: could not use the game's Wayland connection; the runtime opens its own window.");
		return false;
	}
	wl.proxy_set_queue(weave.display_wrapper, weave.queue);
	weave.registry = wl.proxy_marshal_flags(weave.display_wrapper, 1, core.registry, 1, 0, nullptr); // wl_display.get_registry
	if (weave.registry) {
		add_listener(weave.registry, registry_listener);
	}
	if (!weave.registry || wl.display_roundtrip_queue(weave.display, weave.queue) < 0) {
		destroy_weave();
		log_warn("Wayland: a round trip on the game's Wayland connection failed; the runtime opens its own window.");
		return false;
	}
	if (!weave.compositor || !weave.subcompositor || !weave.viewporter) {
		const char *missing = !weave.compositor ? "wl_compositor" : (!weave.subcompositor ? "wl_subcompositor" : "wp_viewporter");
		destroy_weave();
		log_warn("Wayland: the compositor has no ", missing, "; the runtime opens its own window.");
		return false;
	}

	weave.surface = wl.proxy_marshal_flags(weave.compositor, 0, core.surface, wl.proxy_get_version(weave.compositor), 0, nullptr);
	if (!weave.surface) {
		destroy_weave();
		log_warn("Wayland: could not make the surface; the runtime opens its own window.");
		return false;
	}
	add_listener(weave.surface, surface_listener);
	// The mouse goes through to the game window underneath.
	WlProxy *empty = wl.proxy_marshal_flags(weave.compositor, 1, core.region, wl.proxy_get_version(weave.compositor), 0, nullptr);
	if (empty) {
		wl.proxy_marshal_flags(weave.surface, 5, nullptr, wl.proxy_get_version(weave.surface), 0, empty); // set_input_region
		destroy_with(empty, 0);
	}
	weave.viewport = wl.proxy_marshal_flags(weave.viewporter, 1, &viewport_interface, 1, 0, nullptr, weave.surface);
	if (weave.fractional_manager) {
		weave.fractional = wl.proxy_marshal_flags(weave.fractional_manager, 1, &fractional_interface, 1, 0, nullptr, weave.surface);
		if (weave.fractional) {
			add_listener(weave.fractional, fractional_listener);
		}
	}
	make_subsurface();
	if (!weave.viewport || !weave.subsurface) {
		destroy_weave();
		log_warn("Wayland: could not make the sub-surface; the runtime opens its own window.");
		return false;
	}

	// Made hidden (one pixel), and mapped once with a transparent pixel, so
	// the compositor tells the scale of the output the window is on. It is
	// fitted to the window when shown, with Godot's scale (show_wayland()).
	uint32_t device_w = 0;
	uint32_t device_h = 0;
	wayland_game_window_size(device_w, device_h);
	weave.hidden = true;
	weave.hide_landed = true; // it never covered the game window
	set_destination(1, 1);
	weave.probe_buffer = make_probe_buffer();
	if (weave.probe_buffer) {
		wl.proxy_marshal_flags(weave.surface, 1, nullptr, wl.proxy_get_version(weave.surface), 0, weave.probe_buffer, 0, 0); // attach
		wl.proxy_marshal_flags(weave.surface, 2, nullptr, wl.proxy_get_version(weave.surface), 0, 0, 0, 1, 1); // damage
	}
	wl.proxy_marshal_flags(weave.surface, 6, nullptr, wl.proxy_get_version(weave.surface), 0); // commit
	for (int i = 0; i < 2 && !weave.scale120; i++) {
		wl.display_roundtrip_queue(weave.display, weave.queue);
	}
	weave.device_width = device_w;
	weave.device_height = device_h;
	weave.geometry_dirty = false; // the session is created with this size
	wl.display_flush(weave.display);

	wl_display_ = display;
	wl_surface_ = weave.surface;
	log_info("Wayland: the 3D image goes into the game window (a sub-surface; window ", (int64_t)device_w, "x", (int64_t)device_h,
			" px).");
	return true;
}

void OverlayWindow::get_wayland_size(uint32_t &r_width, uint32_t &r_height) const {
	r_width = wl_surface_ ? weave.device_width : 0;
	r_height = wl_surface_ ? weave.device_height : 0;
}

uint32_t OverlayWindow::get_wayland_refresh() const {
	if (!wl_surface_ || !weave.on_output) {
		return 0;
	}
	for (const Output &output : weave.outputs) {
		if (output.proxy == weave.on_output) {
			return output.refresh;
		}
	}
	return 0;
}

int OverlayWindow::get_wayland_outputs(uint32_t &r_width, uint32_t &r_height) const {
	r_width = 0;
	r_height = 0;
	int count = 0;
	if (wl_surface_) {
		for (const Output &output : weave.outputs) {
			if (output.proxy && output.entered) {
				r_width = output.width;
				r_height = output.height;
				count++;
			}
		}
	}
	return count;
}

bool OverlayWindow::take_wayland_geometry(uint32_t &r_width, uint32_t &r_height) {
	if (!wl_surface_ || !weave.geometry_dirty) {
		return false;
	}
	weave.geometry_dirty = false;
	r_width = weave.device_width;
	r_height = weave.device_height;
	return r_width > 0 && r_height > 0;
}

void OverlayWindow::show_wayland() {
	if (wl_surface_ && weave.hidden) {
		// Fitted at Godot's scale and the window's current size from the
		// start: at a guessed scale the 3D image would overflow the window
		// (a sub-surface is not clipped to its parent) until the next frame.
		take_events_and_scale();
		forget_hide_callback();
		weave.hidden = false;
		if (weave.unmapped) {
			weave.unmapped = false;
			make_subsurface();
		}
		uint32_t device_w = 0;
		uint32_t device_h = 0;
		wayland_game_window_size(device_w, device_h);
		fit_viewport(device_w ? device_w : weave.device_width, device_h ? device_h : weave.device_height);
		wl.display_flush(weave.display);
	}
}

void OverlayWindow::dispatch_wayland() {
	if (wl_surface_) {
		wl.display_dispatch_queue_pending(weave.display, weave.queue);
	}
}

void OverlayWindow::hide_wayland() {
	if (wl_surface_ && !weave.hidden) {
		weave.hidden = true;
		set_destination(1, 1);
		forget_hide_callback();
		// Through a wrapper on the plugin's queue, so the callback's event
		// comes there whatever queue a Vulkan driver set on the surface.
		if (WlProxy *surface = (WlProxy *)wl.proxy_create_wrapper(weave.surface)) {
			wl.proxy_set_queue(surface, weave.queue);
			weave.hide_callback = wl.proxy_marshal_flags(surface, 3, core.callback, wl.proxy_get_version(surface), 0, nullptr); // frame
			wl.proxy_wrapper_destroy(surface);
		}
		if (weave.hide_callback) {
			add_listener(weave.hide_callback, callback_listener);
		}
		wl.display_flush(weave.display);
	}
}

bool OverlayWindow::is_wayland_hidden() const {
	return wl_surface_ && weave.hidden;
}

bool OverlayWindow::wayland_hide_landed() const {
	return wl_surface_ && weave.hide_landed;
}

bool OverlayWindow::wayland_covers_window() const {
	return wl_surface_ && (!weave.hidden || (!weave.hide_landed && !weave.unmapped));
}

void OverlayWindow::commit_wayland_hide() {
	if (!wl_surface_ || !weave.hidden || weave.hide_landed || weave.unmapped) {
		return;
	}
	// Otherwise only the runtime commits on the surface: its Vulkan driver's
	// attach and commit are not to be split. A runtime that has presented
	// nothing since the hide is not in the middle of one.
	wl.proxy_marshal_flags(weave.surface, 6, nullptr, wl.proxy_get_version(weave.surface), 0); // commit
	wl.display_flush(weave.display);
}

void OverlayWindow::unmap_wayland() {
	if (!wl_surface_ || !weave.hidden || weave.unmapped || !weave.subsurface) {
		return;
	}
	// Unmaps at once; the wl_surface the runtime holds stays valid.
	destroy_with(weave.subsurface, 0);
	weave.unmapped = true;
	wl.display_flush(weave.display);
	log_info("Wayland: the runtime stopped presenting; the sub-surface is unmapped.");
}

void OverlayWindow::destroy_wayland() {
	if (wl_surface_) {
		finish_wayland_window_move(); // only asked for with a sub-surface
		destroy_weave();
		log_info("Wayland: the sub-surface is gone.");
	}
	wl_display_ = nullptr;
	wl_surface_ = nullptr;
}

void OverlayWindow::sync_wayland(int32_t &r_width, int32_t &r_height) {
	r_width = 0;
	r_height = 0;
	if (!wl_surface_) {
		return;
	}
	take_events_and_scale();
	if (current_scale() != weave.scale_logged) {
		weave.scale_logged = current_scale();
		log_info("Wayland: the game window's scale is ", weave.scale_logged, ".");
	}
	uint32_t device_w = 0;
	uint32_t device_h = 0;
	wayland_game_window_size(device_w, device_h);
	if (device_w == 0 || device_h == 0) {
		return;
	}
	// Godot takes a new scale at once and makes its buffer for it at a later
	// draw, so a new scale first meets buffer sizes made at the old one: on a
	// scale change the viewport follows once the buffer size differs from the
	// one seen when the scale changed (Godot's buffer for the new scale), or
	// after SCALE_FALLBACK_FRAMES (the size need not change with the scale).
	// Else a 2x to 1x move would show the image at twice the window's size
	// (a sub-surface is not clipped to its parent).
	if (current_scale() != weave.fit_scale) {
		if (weave.scale_wait++ == 0) {
			weave.scale_from_width = device_w;
			weave.scale_from_height = device_h;
		}
		// And the buffer is Godot's window size (device pixels under Wayland,
		// taken with the new scale): not one made for a resize that came in
		// before the scale.
		godot::DisplayServer *ds = godot::Engine::get_singleton()->has_singleton("DisplayServer") ? godot::DisplayServer::get_singleton() : nullptr;
		const godot::Vector2i window = ds ? ds->window_get_size(godot::DisplayServer::MAIN_WINDOW_ID) : godot::Vector2i();
		const bool new_buffer = (device_w != weave.scale_from_width || device_h != weave.scale_from_height) &&
				(int64_t)device_w == window.x && (int64_t)device_h == window.y;
		if (new_buffer || weave.scale_wait > SCALE_FALLBACK_FRAMES) {
			fit_viewport(device_w, device_h);
		}
	} else if (device_w != weave.fit_width || device_h != weave.fit_height) {
		fit_viewport(device_w, device_h);
	} else {
		weave.scale_wait = 0;
	}
	if (device_w != weave.device_width || device_h != weave.device_height) {
		weave.device_width = device_w;
		weave.device_height = device_h;
		weave.geometry_dirty = true;
	}
	wl.display_flush(weave.display);
	r_width = (int32_t)device_w;
	r_height = (int32_t)device_h;
}

} // namespace dxr

#endif // __linux__ && !__ANDROID__
