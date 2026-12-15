// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Editor-only parts, registered at the EDITOR level:
//
//   DisplayXREditorPlugin     adds the parts below to the editor, and the
//                             DisplayXR menu in the 3D editor's toolbar (add a
//                             rig, project check)
//   DisplayXRExportPlugin     writes <exe>.displayxr.json (the DisplayXR app
//                             manifest) and its icons next to a Windows export,
//                             so DisplayXR launchers can list the app; on
//                             request also registers the export in
//                             %LOCALAPPDATA%\DisplayXR\apps
//   DisplayXRAndroidExportPlugin  adds the OpenXR loader and the manifest
//                             entries an Android export needs to reach the
//                             DisplayXR runtime
//   DisplayXRGizmoPlugin      draws the rigs in the 3D view: the convergence
//                             plane of a DisplayXRCamera, the virtual display of
//                             a DisplayXRDisplay
//   DisplayXRSceneMenuPlugin  the Scene dock's right-click items that add a rig
//
// The project check dialog is in displayxr_editor_check.*.

#pragma once

#include <godot_cpp/classes/editor_context_menu_plugin.hpp>
#include <godot_cpp/classes/editor_export_platform.hpp>
#include <godot_cpp/classes/editor_export_plugin.hpp>
#include <godot_cpp/classes/editor_node3d_gizmo_plugin.hpp>
#include <godot_cpp/classes/editor_plugin.hpp>
#include <godot_cpp/classes/node3d.hpp>
#include <godot_cpp/classes/texture2d.hpp>

namespace godot {

class DisplayXRProjectCheck;
class MenuButton;

class DisplayXRExportPlugin : public EditorExportPlugin {
	GDCLASS(DisplayXRExportPlugin, EditorExportPlugin);

public:
	String _get_name() const override;
	bool _supports_platform(const Ref<EditorExportPlatform> &p_platform) const override;
	void _export_begin(const PackedStringArray &p_features, bool p_is_debug, const String &p_path, uint32_t p_flags) override;
	void _export_end() override;

	// The manifest's settings (Project Settings > DisplayXR > App Manifest).
	static void register_project_settings();
	// Manifest spec 3.4: lowercase letters, digits and '-', 1-32 characters,
	// starting with a letter or a digit.
	static bool is_valid_app_id(const String &p_id);

protected:
	static void _bind_methods() {}

private:
	String export_path;
};

// Android exports with XR Mode = OpenXR (Godot's OpenXR module). Godot does
// not bundle the OpenXR loader on Android, so this adds the Khronos loader,
// whose manifest lets the app query OpenXR runtimes, and the queries that
// let the app see and wake the DisplayXR runtime. It also puts the app on
// the runtime's service (com.displayxr.force_ipc): the runtime's in-process
// path needs an app that binds its own surface, which this plugin does not
// do on Android yet. With the DisplayXR client
// library (DisplayXR-Client-<version>.aar, from a runtime release) in
// addons/displayxr/android/, that goes in too: it wakes the runtime before
// the loader looks for it and carries the runtime's Vulkan queue layer. A
// local library brings no dependencies of its own, so its one dependency,
// androidx.startup, is added with it. It needs Min SDK 29, as the runtime
// does (Godot's default for Vulkan). Godot adds dependencies and manifest
// entries in Gradle builds only.
class DisplayXRAndroidExportPlugin : public EditorExportPlugin {
	GDCLASS(DisplayXRAndroidExportPlugin, EditorExportPlugin);

public:
	// The loader version Godot 4.8's own Android build names
	// (openxrLoaderVersion in platform/android/java/app/config.gradle).
	static constexpr const char *OPENXR_LOADER = "org.khronos.openxr:openxr_loader_for_android:1.1.63";
	// What the DisplayXR client library depends on (its build.gradle).
	static constexpr const char *ANDROIDX_STARTUP = "androidx.startup:startup-runtime:1.1.1";
	static constexpr int CLIENT_MIN_SDK = 29;
	// Godot's Min SDK when the preset leaves it empty (AndroidSDKManager).
	static constexpr int GODOT_MIN_SDK = 24;
	static constexpr int GODOT_VULKAN_MIN_SDK = 29;

	String _get_name() const override;
	bool _supports_platform(const Ref<EditorExportPlatform> &p_platform) const override;
	PackedStringArray _get_android_dependencies(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const override;
	PackedStringArray _get_android_libraries(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const override;
	String _get_android_manifest_element_contents(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const override;
	String _get_android_manifest_application_element_contents(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const override;

	// The newest DisplayXR-Client*.aar in addons/displayxr/android/, as a
	// res:// path; empty if there is none.
	static String find_client_library();
	// The Min SDK an export gets for the preset's gradle_build/min_sdk value:
	// empty is Godot's default, 29 with Vulkan (the Mobile or Forward+
	// renderer on the vulkan driver), else 24.
	static int effective_min_sdk(const String &p_min_sdk);

protected:
	static void _bind_methods() {}

private:
	bool exports_openxr() const;
};

class DisplayXRGizmoPlugin : public EditorNode3DGizmoPlugin {
	GDCLASS(DisplayXRGizmoPlugin, EditorNode3DGizmoPlugin);

public:
	DisplayXRGizmoPlugin();

	String _get_gizmo_name() const override;
	bool _has_gizmo(Node3D *p_node) const override;
	void _redraw(const Ref<EditorNode3DGizmo> &p_gizmo) override;

protected:
	static void _bind_methods() {}
};

class DisplayXRSceneMenuPlugin : public EditorContextMenuPlugin {
	GDCLASS(DisplayXRSceneMenuPlugin, EditorContextMenuPlugin);

public:
	void _get_menu_options(const TypedDictionary<StringName, Variant> &p_data) override;

protected:
	static void _bind_methods() {}

private:
	void add_camera_rig(const Dictionary &p_data);
	void add_display_rig(const Dictionary &p_data);
};

class DisplayXREditorPlugin : public EditorPlugin {
	GDCLASS(DisplayXREditorPlugin, EditorPlugin);

public:
	enum RigKind {
		RIG_CAMERA, // camera-centric: DisplayXRCamera
		RIG_DISPLAY, // display-centric: DisplayXRDisplay
	};

	void _enter_tree() override;
	void _exit_tree() override;

	// Adds a ready-to-use rig to the edited scene, as one undo step, and
	// selects it: an XROrigin3D with the rig node, under p_target (if null,
	// the first selected node, else the scene root). On an XROrigin3D, or a
	// camera under one, only the rig node is added there. With no scene open,
	// the XROrigin3D becomes the scene's root. Returns the rig node.
	static Node *add_rig(RigKind p_kind, Node *p_target = nullptr);
	// Opens the main scene and adds a camera-centric rig at its root.
	static void add_rig_to_main_scene();
	// A file of the addon folder (the one holding displayxr.gdextension).
	static String get_addon_path(const String &p_file);
	// The editor icon of one of the plugin's node classes, null if not imported yet.
	static Ref<Texture2D> get_class_icon(const String &p_class);

protected:
	static void _bind_methods() {}

private:
	enum MenuId {
		MENU_ADD_CAMERA_RIG,
		MENU_ADD_DISPLAY_RIG,
		MENU_PROJECT_CHECK,
	};

	void on_menu_id(int64_t p_id);
	void update_menu_icons();
	void open_project_check();

	Ref<DisplayXRExportPlugin> export_plugin;
	Ref<DisplayXRAndroidExportPlugin> android_export_plugin;
	Ref<DisplayXRGizmoPlugin> gizmo_plugin;
	Ref<DisplayXRSceneMenuPlugin> scene_menu_plugin;
	MenuButton *menu = nullptr;
	DisplayXRProjectCheck *project_check = nullptr;
};

} // namespace godot
