// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_interface.h"
#include "displayxr_rig.h"
#include "dxr_overlay_win32.h"

#include <gdextension_interface.h>

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/xr_server.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

static Ref<DisplayXRInterface> displayxr_interface;

static void initialize_displayxr(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_CORE) {
		// The CORE level runs before Godot creates its window. In the game
		// only: the editor keeps Godot's own DPI handling.
		ProjectSettings *ps = ProjectSettings::get_singleton();
		const bool wanted = !(ps && ps->has_setting(DisplayXRInterface::SETTING_PER_MONITOR_DPI)) ||
				(bool)ps->get_setting(DisplayXRInterface::SETTING_PER_MONITOR_DPI);
		if (wanted && !Engine::get_singleton()->is_editor_hint()) {
			dxr::make_process_per_monitor_dpi_aware();
		}
		return;
	}
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}

	GDREGISTER_CLASS(DisplayXRInterface);
	GDREGISTER_VIRTUAL_CLASS(DisplayXRRig);
	GDREGISTER_CLASS(DisplayXRCamera);
	GDREGISTER_CLASS(DisplayXRDisplay);

	DisplayXRInterface::register_project_settings();
}

static void remove_interface() {
	if (displayxr_interface.is_null()) {
		return;
	}
	if (displayxr_interface->is_initialized()) {
		displayxr_interface->uninitialize();
	}
	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server) {
		xr_server->remove_interface(displayxr_interface);
	}
	displayxr_interface.unref();
}

// The XRServer singleton is published after the SCENE and EDITOR levels, so
// the interface is added from the main loop startup callback. It runs before
// the main scene is ready. The interface is added in the game only. It starts
// when a DisplayXRCamera / DisplayXRDisplay is ready (auto_start), or from
// script: XRServer.find_interface("DisplayXR").initialize().
static void startup_displayxr() {
	if (Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	XRServer *xr_server = XRServer::get_singleton();
	if (!xr_server) {
		return;
	}
	displayxr_interface.instantiate();
	xr_server->add_interface(displayxr_interface);
}

// Ends the session while the rendering server is still up.
static void shutdown_displayxr() {
	remove_interface();
}

static void uninitialize_displayxr(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	remove_interface();
}

extern "C" {
GDExtensionBool GDE_EXPORT displayxr_library_init(GDExtensionInterfaceGetProcAddress p_get_proc_address,
		GDExtensionClassLibraryPtr p_library, GDExtensionInitialization *r_initialization) {
	GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);
	init_obj.register_initializer(initialize_displayxr);
	init_obj.register_terminator(uninitialize_displayxr);
	init_obj.register_startup_callback(startup_displayxr);
	init_obj.register_shutdown_callback(shutdown_displayxr);
	init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_CORE);
	return init_obj.init();
}
}
