// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Moves the game window under Wayland, see dxr_wayland.h. libdbus is loaded
// at run time, as libwayland-client is; the few declarations used are spelled
// out below. The connection is a private one, made for the call.

#if defined(__linux__) && !defined(__ANDROID__)

#include "dxr_wayland.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <string>

namespace dxr {

namespace {

// <dbus/dbus.h>, as far as used.
struct BusConnection;
struct BusMessage;
struct BusError { // DBusError's layout
	const char *name;
	const char *message;
	unsigned int dummy1 : 1, dummy2 : 1, dummy3 : 1, dummy4 : 1, dummy5 : 1;
	void *padding1;
};
constexpr int TYPE_END = 0;
constexpr int TYPE_BOOLEAN = 'b';
constexpr int TYPE_INT32 = 'i';
constexpr int TYPE_UINT32 = 'u';

constexpr int REPLY_TIMEOUT_MS = 1000;

struct Bus {
	uint32_t (*threads_init_default)();
	void (*error_init)(BusError *);
	void (*error_free)(BusError *);
	BusConnection *(*open_private)(const char *, BusError *);
	void (*set_exit_on_disconnect)(BusConnection *, uint32_t);
	void (*connection_close)(BusConnection *);
	void (*connection_unref)(BusConnection *);
	BusMessage *(*new_method_call)(const char *, const char *, const char *, const char *);
	uint32_t (*append_args)(BusMessage *, int, ...);
	BusMessage *(*send_with_reply_and_block)(BusConnection *, BusMessage *, int, BusError *);
	uint32_t (*get_args)(BusMessage *, BusError *, int, ...);
	void (*message_unref)(BusMessage *);
};

// The request. Only the worker writes it while the state is PENDING, only the
// main thread otherwise.
struct Move {
	int32_t x = 0;
	int32_t y = 0;
	char why[160] = {};
};
Move move;
std::atomic<WaylandMove> move_state{ WaylandMove::NONE };
pthread_t worker;
bool worker_started = false; // and not joined yet

void set_why(const char *p_why) {
	std::strncpy(move.why, p_why ? p_why : "no reason given", sizeof(move.why) - 1);
	move.why[sizeof(move.why) - 1] = 0;
}

template <typename T>
bool load(void *p_lib, const char *p_name, T &r_function) {
	r_function = reinterpret_cast<T>(dlsym(p_lib, p_name));
	return r_function != nullptr;
}

bool load_bus(Bus &r_bus) {
	void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL); // stays loaded
	return lib && load(lib, "dbus_threads_init_default", r_bus.threads_init_default) &&
			load(lib, "dbus_error_init", r_bus.error_init) && load(lib, "dbus_error_free", r_bus.error_free) &&
			load(lib, "dbus_connection_open_private", r_bus.open_private) &&
			load(lib, "dbus_connection_set_exit_on_disconnect", r_bus.set_exit_on_disconnect) &&
			load(lib, "dbus_connection_close", r_bus.connection_close) &&
			load(lib, "dbus_connection_unref", r_bus.connection_unref) &&
			load(lib, "dbus_message_new_method_call", r_bus.new_method_call) &&
			load(lib, "dbus_message_append_args", r_bus.append_args) &&
			load(lib, "dbus_connection_send_with_reply_and_block", r_bus.send_with_reply_and_block) &&
			load(lib, "dbus_message_get_args", r_bus.get_args) && load(lib, "dbus_message_unref", r_bus.message_unref);
}

// The session bus's address, as libdbus finds it on a systemd desktop.
std::string session_bus_address() {
	const char *address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
	if (address && *address) {
		return address;
	}
	const char *run = std::getenv("XDG_RUNTIME_DIR");
	return run && *run ? std::string("unix:path=") + run + "/bus" : std::string();
}

// The bus wants a Hello first. dbus_bus_get_private() would say it, but wait
// for the answer much longer.
bool say_hello(const Bus &p_bus, BusConnection *p_connection, BusError &r_error) {
	BusMessage *hello = p_bus.new_method_call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello");
	if (!hello) {
		return false;
	}
	BusMessage *reply = p_bus.send_with_reply_and_block(p_connection, hello, REPLY_TIMEOUT_MS, &r_error);
	p_bus.message_unref(hello);
	if (!reply) {
		return false;
	}
	p_bus.message_unref(reply);
	return true;
}

bool move_window() {
	static Bus bus; // one worker at a time
	static const bool loaded = load_bus(bus);
	if (!loaded) {
		set_why("libdbus-1 is not there");
		return false;
	}
	bus.threads_init_default();
	BusError error;
	bus.error_init(&error);
	const std::string address = session_bus_address();
	if (address.empty()) {
		set_why("no session bus");
		return false;
	}
	BusConnection *connection = bus.open_private(address.c_str(), &error);
	if (!connection) {
		set_why(error.message);
		bus.error_free(&error);
		return false;
	}
	bus.set_exit_on_disconnect(connection, 0);
	uint32_t moved = 0;
	BusMessage *call = nullptr;
	if (say_hello(bus, connection, error)) {
		call = bus.new_method_call("org.displayxr.WindowGeometry", "/org/displayxr/WindowPlacement",
				"org.displayxr.WindowPlacement1", "MoveWindow");
	}
	if (call) {
		// Process 0 is the caller, also in a sandbox with process ids of its own.
		const uint32_t process = 0;
		if (bus.append_args(call, TYPE_UINT32, &process, TYPE_INT32, &move.x, TYPE_INT32, &move.y, TYPE_END)) {
			BusMessage *reply = bus.send_with_reply_and_block(connection, call, REPLY_TIMEOUT_MS, &error);
			if (reply) {
				if (bus.get_args(reply, &error, TYPE_BOOLEAN, &moved, TYPE_END) && !moved) {
					set_why("it refused");
				}
				bus.message_unref(reply);
			}
		}
		bus.message_unref(call);
	}
	if (error.name) {
		moved = 0;
		set_why(error.message);
	}
	bus.error_free(&error);
	bus.connection_close(connection);
	bus.connection_unref(connection);
	return moved != 0;
}

void *run_move(void *) {
	const bool moved = move_window();
	move_state.store(moved ? WaylandMove::MOVED : WaylandMove::NOT_MOVED, std::memory_order_release);
	return nullptr;
}

} // namespace

void request_wayland_window_move(int32_t p_x, int32_t p_y) {
	finish_wayland_window_move();
	move.x = p_x;
	move.y = p_y;
	set_why(nullptr);
	move_state.store(WaylandMove::PENDING, std::memory_order_relaxed);
	worker_started = pthread_create(&worker, nullptr, run_move, nullptr) == 0;
	if (!worker_started) {
		set_why("no thread");
		move_state.store(WaylandMove::NOT_MOVED, std::memory_order_relaxed);
	}
}

WaylandMove take_wayland_window_move(const char *&r_why) {
	const WaylandMove state = move_state.load(std::memory_order_acquire);
	r_why = move.why;
	if (state == WaylandMove::MOVED || state == WaylandMove::NOT_MOVED) {
		finish_wayland_window_move();
	}
	return state;
}

void finish_wayland_window_move() {
	if (worker_started) {
		pthread_join(worker, nullptr);
		worker_started = false;
	}
	move_state.store(WaylandMove::NONE, std::memory_order_relaxed);
}

} // namespace dxr

#endif
