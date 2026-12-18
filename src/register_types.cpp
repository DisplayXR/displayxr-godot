// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_auto_convergence.h"
#include "displayxr_interface.h"
#include "displayxr_local_2d.h"
#include "displayxr_openxr.h"
#include "displayxr_rig.h"
#include "displayxr_window_ui.h"
#include "dxr_platform.h"
#include "dxr_settings.h"
#include "dxr_wayland.h"

#ifdef DEBUG_ENABLED
#include "displayxr_editor.h" // not in release builds (see SConstruct)
#include "displayxr_editor_check.h"
#include <godot_cpp/classes/editor_plugin_registration.hpp>
#endif

#include <gdextension_interface.h>

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/xr_server.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

// The interface exists from the SCENE level on, in the editor too, so the
// DisplayXR singleton resolves when scripts are parsed. It is added to the
// XRServer (and can start) in the game only.
static Ref<DisplayXRInterface> displayxr_interface;

// Whether Godot will start its OpenXR module: --xr-mode on / off, else the
// project setting (Godot's own rule). At the CORE level Godot has not applied
// --xr-mode yet and OS.get_cmdline_args() does not carry it there, so the
// process command line is read here.
static bool openxr_module_wanted() {
	const int argument = dxr::xr_mode_argument();
	if (argument >= 0) {
		return argument == 1;
	}
	return (bool)dxr::get_setting("xr/openxr/enabled", false);
}

static void initialize_displayxr(ModuleInitializationLevel p_level) {
	const bool editor = Engine::get_singleton()->is_editor_hint();
	switch (p_level) {
		case MODULE_INITIALIZATION_LEVEL_CORE:
			// The CORE level runs before Godot creates its window. In the game
			// only: the editor keeps Godot's own DPI handling.
			if (!editor && (bool)dxr::get_setting(DisplayXRInterface::SETTING_PER_MONITOR_DPI, true)) {
				dxr::make_process_per_monitor_dpi_aware();
			}
			// With Godot's OpenXR module on, DisplayXR rides on it (any
			// renderer). Wrappers must be registered at the CORE level, before
			// Godot creates the OpenXR instance. Godot frees them when OpenXR
			// shuts down.
			GDREGISTER_INTERNAL_CLASS(DisplayXROpenXRExtension);
			if (!editor && openxr_module_wanted()) {
				// Linux: before Godot's OpenXR module loads the runtime.
				dxr::load_system_libstdcxx();
				// Wayland: before Godot creates its Vulkan instance and its
				// window, so the 3D image can go into that window.
				dxr::arm_wayland_window_capture();
				memnew(DisplayXROpenXRExtension)->register_extension_wrapper();
			}
			break;
		case MODULE_INITIALIZATION_LEVEL_SCENE:
			// One interface per process: scripts reach it through
			// DisplayXRInterface.get_singleton() (an engine singleton must not be
			// RefCounted, which XR interfaces are).
			GDREGISTER_ABSTRACT_CLASS(DisplayXRInterface);
			GDREGISTER_ABSTRACT_CLASS(DisplayXRRig);
			GDREGISTER_CLASS(DisplayXRCamera);
			GDREGISTER_CLASS(DisplayXRDisplay);
			GDREGISTER_CLASS(DisplayXRAutoConvergence);
			GDREGISTER_INTERNAL_CLASS(DisplayXRPickInput);
			GDREGISTER_CLASS(DisplayXRWindowUI);
			GDREGISTER_CLASS(DisplayXRLocal2D);
			DisplayXRInterface::register_project_settings();
			DisplayXRInput::register_project_settings();
			displayxr_interface = Ref<DisplayXRInterface>(memnew(DisplayXRInterface));
			break;
#ifdef DEBUG_ENABLED
		case MODULE_INITIALIZATION_LEVEL_EDITOR:
			GDREGISTER_INTERNAL_CLASS(DisplayXRExportPlugin);
			GDREGISTER_INTERNAL_CLASS(DisplayXRAndroidExportPlugin);
			GDREGISTER_INTERNAL_CLASS(DisplayXRGizmoPlugin);
			GDREGISTER_INTERNAL_CLASS(DisplayXRSceneMenuPlugin);
			GDREGISTER_INTERNAL_CLASS(DisplayXRProjectCheck);
			GDREGISTER_INTERNAL_CLASS(DisplayXREditorPlugin);
			EditorPlugins::add_by_type<DisplayXREditorPlugin>();
			DisplayXRExportPlugin::register_project_settings();
			break;
#endif
		default:
			break;
	}
}

// Ends the session (while the rendering server is still up) and takes the
// interface out of the XRServer.
static void remove_interface() {
	if (displayxr_interface.is_null()) {
		return;
	}
	if (displayxr_interface->is_initialized()) {
		displayxr_interface->uninitialize();
	}
	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server && xr_server->find_interface(displayxr_interface->get_name()) == displayxr_interface) {
		xr_server->remove_interface(displayxr_interface);
	}
}

// The XRServer singleton is published after the SCENE and EDITOR levels, so
// the interface is added from the main loop startup callback. It runs before
// the main scene is ready. The interface starts when a DisplayXRCamera /
// DisplayXRDisplay is ready (auto_start), or from script:
// DisplayXR.initialize().
static void startup_displayxr() {
	if (Engine::get_singleton()->is_editor_hint() || displayxr_interface.is_null()) {
		return;
	}
	if (XRServer *xr_server = XRServer::get_singleton()) {
		xr_server->add_interface(displayxr_interface);
	}
}

static void shutdown_displayxr() {
	remove_interface();
}

static void uninitialize_displayxr(ModuleInitializationLevel p_level) {
#ifdef DEBUG_ENABLED
	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR) {
		EditorPlugins::remove_by_type<DisplayXREditorPlugin>();
		return;
	}
#endif
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE && displayxr_interface.is_valid()) {
		remove_interface();
		displayxr_interface.unref();
	}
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
