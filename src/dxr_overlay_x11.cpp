// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The child window on X11 (desktop Linux), for XR_DXR_xlib_window_binding.
// Under Wayland the OverlayWindow is a sub-surface instead, made by
// create_in_wayland_window() (dxr_overlay_wayland.cpp); the calls below hand
// over to it then.
//
// libX11 is loaded at run time, as Godot loads it, so the plugin builds
// without X11 headers and loads where there is no X11 (Wayland, headless):
// without libX11 or an X display there is no child window, and the runtime
// opens its own window.
//
// The child selects no events, so X delivers the mouse and the keyboard to
// the deepest window that does, Godot's. It is clipped to and moves with the
// game window, so only its size needs following. The plugin's own Xlib
// connection is kept open for the life of the process: the runtime derives
// its XCB connection from it and may hold it until the session is gone.
//
// Godot selects SubstructureRedirect on its window and answers no map or
// configure requests, so the child is override-redirect: otherwise the X
// server would turn its map and resize into requests to Godot, and the child
// would never show. Godot also selects SubstructureNotify, and takes the
// child's ConfigureNotify as its own window's size; the child always has the
// game window's size, so that changes nothing once the child caught up.

#if defined(__linux__) && !defined(__ANDROID__)

#include "dxr_overlay_window.h"

#include "dxr_common.h"

#include <atomic>
#include <cstring>
#include <dlfcn.h>
#include <unistd.h>

namespace dxr {

namespace {

// Xlib types and constants, mirrored so no X11 header is needed. A Window,
// an Atom and a Pixmap are XIDs (unsigned long); Display and Visual are
// opaque.
using XWindow = unsigned long;
using XAtom = unsigned long;
using XErrorHandler = int (*)(void *, void *);
constexpr int X_SUCCESS = 0;
constexpr int X_FALSE = 0;
constexpr int X_TRUE = 1;
constexpr XAtom XA_CARDINAL = 6;
constexpr XAtom XA_STRING = 31;
constexpr XAtom XA_WM_CLASS = 67;
constexpr int COPY_FROM_PARENT = 0;
constexpr unsigned int INPUT_OUTPUT = 1;
constexpr unsigned long CW_BACK_PIXMAP = 1L << 0;
constexpr unsigned long CW_BORDER_PIXEL = 1L << 3;
constexpr unsigned long CW_OVERRIDE_REDIRECT = 1L << 9;

// XSetWindowAttributes, field for field (<X11/Xlib.h>).
struct XSetWindowAttributes {
	unsigned long background_pixmap;
	unsigned long background_pixel;
	unsigned long border_pixmap;
	unsigned long border_pixel;
	int bit_gravity;
	int win_gravity;
	int backing_store;
	unsigned long backing_planes;
	unsigned long backing_pixel;
	int save_under;
	long event_mask;
	long do_not_propagate_mask;
	int override_redirect;
	unsigned long colormap;
	unsigned long cursor;
};

struct Xlib {
	void *(*XOpenDisplay)(const char *);
	int (*XCloseDisplay)(void *);
	XWindow (*XDefaultRootWindow)(void *);
	int (*XQueryTree)(void *, XWindow, XWindow *, XWindow *, XWindow **, unsigned int *);
	int (*XFree)(void *);
	XAtom (*XInternAtom)(void *, const char *, int);
	int (*XGetWindowProperty)(void *, XWindow, XAtom, long, long, int, XAtom, XAtom *, int *,
			unsigned long *, unsigned long *, unsigned char **);
	int (*XGetGeometry)(void *, XWindow, XWindow *, int *, int *, unsigned int *, unsigned int *,
			unsigned int *, unsigned int *);
	XWindow (*XCreateWindow)(void *, XWindow, int, int, unsigned int, unsigned int, unsigned int, int,
			unsigned int, void *, unsigned long, XSetWindowAttributes *);
	int (*XMapWindow)(void *, XWindow);
	int (*XUnmapWindow)(void *, XWindow);
	int (*XMoveResizeWindow)(void *, XWindow, int, int, unsigned int, unsigned int);
	int (*XDestroyWindow)(void *, XWindow);
	int (*XSync)(void *, int);
	XErrorHandler (*XSetErrorHandler)(XErrorHandler);
};

Xlib x = {};
bool xlib_tried = false;
bool xlib_loaded = false;
void *x_display = nullptr; // the plugin's own connection, opened once

template <typename T>
bool load_symbol(void *p_lib, T &r_function, const char *p_name) {
	r_function = reinterpret_cast<T>(dlsym(p_lib, p_name));
	return r_function != nullptr;
}

// Called on the main thread only (session creation, the frame hooks).
bool load_xlib() {
	if (xlib_tried) {
		return xlib_loaded;
	}
	xlib_tried = true;
	// The SONAME: a machine without the X11 development files has no
	// unversioned libX11.so. Godot has usually loaded it already.
	void *lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
	if (!lib) {
		lib = dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL);
	}
	if (!lib) {
		log_info("libX11 is not available; the runtime opens its own window.");
		return false;
	}
	xlib_loaded = load_symbol(lib, x.XOpenDisplay, "XOpenDisplay") &&
			load_symbol(lib, x.XCloseDisplay, "XCloseDisplay") &&
			load_symbol(lib, x.XDefaultRootWindow, "XDefaultRootWindow") &&
			load_symbol(lib, x.XQueryTree, "XQueryTree") &&
			load_symbol(lib, x.XFree, "XFree") &&
			load_symbol(lib, x.XInternAtom, "XInternAtom") &&
			load_symbol(lib, x.XGetWindowProperty, "XGetWindowProperty") &&
			load_symbol(lib, x.XGetGeometry, "XGetGeometry") &&
			load_symbol(lib, x.XCreateWindow, "XCreateWindow") &&
			load_symbol(lib, x.XMapWindow, "XMapWindow") &&
			load_symbol(lib, x.XUnmapWindow, "XUnmapWindow") &&
			load_symbol(lib, x.XMoveResizeWindow, "XMoveResizeWindow") &&
			load_symbol(lib, x.XDestroyWindow, "XDestroyWindow") &&
			load_symbol(lib, x.XSync, "XSync") &&
			load_symbol(lib, x.XSetErrorHandler, "XSetErrorHandler");
	if (!xlib_loaded) {
		log_warn("libX11 lacks a function the child window needs; the runtime opens its own window.");
	}
	return xlib_loaded;
}

// The Shape extension (libXext): a window with an empty bounding shape is
// mapped, and the runtime presents into it, but nothing of it shows. Without
// it a covered child window stays unmapped.
struct Xshape {
	int (*XShapeQueryExtension)(void *, int *, int *);
	void (*XShapeCombineRectangles)(void *, XWindow, int, int, int, void *, int, int, int);
	void (*XShapeCombineMask)(void *, XWindow, int, int, int, unsigned long, int);
};
constexpr int SHAPE_SET = 0;
constexpr int SHAPE_BOUNDING = 0;
Xshape shape = {};

bool load_shape(void *p_display) {
	static const bool available = [p_display]() {
		void *lib = dlopen("libXext.so.6", RTLD_NOW | RTLD_LOCAL);
		int event_base = 0;
		int error_base = 0;
		return lib && load_symbol(lib, shape.XShapeQueryExtension, "XShapeQueryExtension") &&
				load_symbol(lib, shape.XShapeCombineRectangles, "XShapeCombineRectangles") &&
				load_symbol(lib, shape.XShapeCombineMask, "XShapeCombineMask") &&
				shape.XShapeQueryExtension(p_display, &event_base, &error_base);
	}();
	return available;
}

void *open_display() {
	// The runtime uses this connection from its own thread. Xlib makes
	// connections thread-safe only after XInitThreads(), which Godot calls
	// in DisplayServerX11's constructor before it opens its own display;
	// the session (and so this) comes later, from the XR server.
	if (!x_display) {
		x_display = x.XOpenDisplay(nullptr);
		if (!x_display) {
			log_info("no X display (Godot runs on Wayland, or DISPLAY is not set); the runtime opens its own window.");
		}
	}
	return x_display;
}

// An X error goes to one handler for the whole process: Godot's logs it as an
// engine error (Xlib's own default ends the process). While a trap lives,
// errors on the plugin's connection (a window that is already gone) are
// counted instead; errors on any other connection go to the handler that was
// set before. A request without a reply reports its error later: XSync
// inside the trap to catch it. The runtime shares the connection from its
// own thread, and its handler call can come on that thread: an error of the
// runtime's in the few calls a trap spans counts as the trap's (the plugin
// tries again next frame) and is not logged.
XErrorHandler previous_handler = nullptr; // never count_error itself
std::atomic<int> trapped_errors{ 0 };

int count_error(void *p_display, void *p_event) {
	if (p_display == x_display) {
		trapped_errors++;
		return 0;
	}
	return previous_handler ? previous_handler(p_display, p_event) : 0;
}

class ErrorTrap {
public:
	ErrorTrap() {
		trapped_errors = 0;
		const XErrorHandler previous = x.XSetErrorHandler(count_error);
		// Another thread that swapped handlers while a trap lived can leave
		// count_error installed; chaining to it would call itself forever.
		// The handler from before stays the one errors go to.
		if (previous != count_error) {
			previous_handler = previous;
		}
	}
	~ErrorTrap() {
		x.XSetErrorHandler(previous_handler);
	}
	bool failed() const { return trapped_errors > 0; }
};

// _NET_WM_PID of p_window, 0 when it has none.
long window_pid(XWindow p_window, XAtom p_pid_atom) {
	XAtom type = 0;
	int format = 0;
	unsigned long count = 0;
	unsigned long after = 0;
	unsigned char *data = nullptr;
	long pid = 0;
	if (x.XGetWindowProperty(x_display, p_window, p_pid_atom, 0, 1, X_FALSE, XA_CARDINAL, &type, &format, &count, &after, &data) == X_SUCCESS && data) {
		if (format == 32 && count >= 1) {
			pid = *reinterpret_cast<const long *>(data); // format 32 comes as longs
		}
		x.XFree(data);
	}
	return pid;
}

// The window is a game's main window: Godot names its instance (the first
// string of WM_CLASS) "Godot_Engine" in a running game.
bool is_godot_game_window(XWindow p_window) {
	static const char NAME[] = "Godot_Engine";
	XAtom type = 0;
	int format = 0;
	unsigned long count = 0;
	unsigned long after = 0;
	unsigned char *data = nullptr;
	bool godot = false;
	if (x.XGetWindowProperty(x_display, p_window, XA_WM_CLASS, 0, 64, X_FALSE, XA_STRING, &type, &format, &count, &after, &data) == X_SUCCESS && data) {
		godot = format == 8 && count >= sizeof(NAME) && std::memcmp(data, NAME, sizeof(NAME)) == 0; // with its '\0'
		x.XFree(data);
	}
	return godot;
}

bool window_size(XWindow p_window, unsigned int &r_width, unsigned int &r_height) {
	XWindow root = 0;
	int px = 0;
	int py = 0;
	unsigned int border = 0;
	unsigned int depth = 0;
	return x.XGetGeometry(x_display, p_window, &root, &px, &py, &r_width, &r_height, &border, &depth) != 0;
}

struct WindowSearch {
	XAtom pid_atom = 0;
	long pid = 0;
	XWindow best = 0;
	uint64_t best_area = 0;
	bool best_is_godot = false;
};

// The game window: a window of this process a few levels below p_window (a
// window manager puts each top-level window in a frame), Godot's game window
// first (in a PID namespace, such as a Flatpak sandbox, another app's window
// can carry the same PID), then the largest.
void find_game_window(XWindow p_window, int p_depth, WindowSearch &r_search) {
	constexpr int MAX_DEPTH = 4;
	if (p_depth >= MAX_DEPTH) {
		return;
	}
	XWindow root = 0;
	XWindow parent = 0;
	XWindow *children = nullptr;
	unsigned int count = 0;
	if (!x.XQueryTree(x_display, p_window, &root, &parent, &children, &count) || !children) {
		return;
	}
	for (unsigned int i = 0; i < count; i++) {
		unsigned int w = 0;
		unsigned int h = 0;
		// Small helper windows (icons, input method windows) are left out.
		if (window_pid(children[i], r_search.pid_atom) == r_search.pid && window_size(children[i], w, h) && w > 16 && h > 16) {
			const uint64_t area = (uint64_t)w * h;
			const bool godot = is_godot_game_window(children[i]);
			if ((godot && !r_search.best_is_godot) || (godot == r_search.best_is_godot && area > r_search.best_area)) {
				r_search.best = children[i];
				r_search.best_area = area;
				r_search.best_is_godot = godot;
			}
		}
		find_game_window(children[i], p_depth + 1, r_search);
	}
	x.XFree(children);
}

godot::String hex(uint64_t p_value) {
	return "0x" + godot::String::num_uint64(p_value, 16);
}

} // namespace

bool OverlayWindow::create(void *p_parent) {
	destroy();
	const XWindow game = (XWindow)(uintptr_t)p_parent;
	if (!game || !load_xlib() || !open_display()) {
		return false;
	}
	ErrorTrap trap;
	unsigned int w = 0;
	unsigned int h = 0;
	if (!window_size(game, w, h) || w == 0 || h == 0) {
		w = 1;
		h = 1; // sync_to_parent sizes it
	}
	// Made unmapped: show() maps it once the session runs. No background, so
	// the server paints nothing over the game until the runtime presents.
	XSetWindowAttributes attributes = {};
	attributes.background_pixmap = 0; // None
	attributes.border_pixel = 0;
	attributes.override_redirect = X_TRUE;
	const XWindow child = x.XCreateWindow(x_display, game, 0, 0, w, h, 0, COPY_FROM_PARENT, INPUT_OUTPUT, nullptr /* CopyFromParent */,
			CW_BACK_PIXMAP | CW_BORDER_PIXEL | CW_OVERRIDE_REDIRECT, &attributes);
	x.XSync(x_display, X_FALSE);
	if (!child || trap.failed()) {
		if (child) {
			x.XDestroyWindow(x_display, child);
			x.XSync(x_display, X_FALSE);
		}
		log_error("could not create the overlay window in the game window ", hex(game), ".");
		return false;
	}
	window = (uintptr_t)child;
	parent = (uintptr_t)game;
	display = x_display;
	width = w;
	height = h;
	log_info("overlay window ", (int64_t)w, "x", (int64_t)h, " in the game window (X11 window ", hex(game), ").");
	return true;
}

bool OverlayWindow::create_in_game_window() {
	destroy();
	if (!load_xlib() || !open_display()) {
		return false;
	}
	WindowSearch search;
	{
		ErrorTrap trap; // a window can go away while the tree is walked
		x.XSync(x_display, X_FALSE); // Godot's window was just made on its own connection
		search.pid_atom = x.XInternAtom(x_display, "_NET_WM_PID", X_TRUE);
		search.pid = (long)getpid();
		if (search.pid_atom) {
			find_game_window(x.XDefaultRootWindow(x_display), 0, search);
		}
	}
	if (!search.best) {
		log_warn("found no X11 window of this process (Godot may run on Wayland); the runtime opens its own window.");
		// Nothing was handed to the runtime: the connection can go (under
		// Wayland it may have started Xwayland).
		x.XCloseDisplay(x_display);
		x_display = nullptr;
		return false;
	}
	return create((void *)(uintptr_t)search.best);
}

void OverlayWindow::show() {
	if (wl_surface_) {
		show_wayland();
		return;
	}
	if (window && display) {
		ErrorTrap trap;
		if (covered) {
			shape.XShapeCombineMask(display, (XWindow)window, SHAPE_BOUNDING, 0, 0, 0 /* None: the whole window */, SHAPE_SET);
			covered = false;
		}
		x.XMapWindow(display, (XWindow)window);
		x.XSync(display, X_FALSE);
	}
}

bool OverlayWindow::show_covered() {
	if (wl_surface_ || !window || !display || !load_shape(display)) {
		return false;
	}
	ErrorTrap trap;
	shape.XShapeCombineRectangles(display, (XWindow)window, SHAPE_BOUNDING, 0, 0, nullptr, 0, SHAPE_SET, 0);
	covered = true;
	x.XMapWindow(display, (XWindow)window);
	x.XSync(display, X_FALSE);
	return true;
}

void OverlayWindow::uncover() {
	show();
}

void OverlayWindow::hide() {
	if (wl_surface_) {
		hide_wayland();
		return;
	}
	if (window && display) {
		ErrorTrap trap;
		x.XUnmapWindow(display, (XWindow)window);
		x.XSync(display, X_FALSE);
	}
}

void OverlayWindow::destroy() {
	destroy_wayland();
	if (window && display) {
		// A game window that is already gone took the child with it.
		ErrorTrap trap;
		x.XDestroyWindow(display, (XWindow)window);
		x.XSync(display, X_FALSE);
	}
	window = 0;
	parent = 0;
	covered = false;
	display = nullptr; // the connection itself stays open (see the top)
	width = 0;
	height = 0;
}

void OverlayWindow::sync_to_parent(int32_t &r_width, int32_t &r_height) {
	if (wl_surface_) {
		sync_wayland(r_width, r_height);
		return;
	}
	r_width = 0;
	r_height = 0;
	if (!window || !parent || !display) {
		return;
	}
	unsigned int w = 0;
	unsigned int h = 0;
	bool ok;
	{
		ErrorTrap trap;
		ok = window_size((XWindow)parent, w, h) && w > 0 && h > 0;
		if (ok && (w != width || h != height)) {
			x.XMoveResizeWindow(display, (XWindow)window, 0, 0, w, h);
			x.XSync(display, X_FALSE);
			if (!trap.failed()) {
				width = w; // else tried again next frame
				height = h;
			}
		}
		ok = ok && !trap.failed();
	}
	if (ok) {
		r_width = (int32_t)w;
		r_height = (int32_t)h;
	}
}

} // namespace dxr

#endif // __linux__ && !__ANDROID__
