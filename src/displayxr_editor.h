// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Editor-only parts, registered at the EDITOR level:
//
//   DisplayXREditorPlugin  adds the two below to the editor
//   DisplayXRExportPlugin  writes <exe>.displayxr.json (the DisplayXR app
//                          manifest) and its icons next to a Windows export,
//                          so DisplayXR launchers can list the app
//   DisplayXRGizmoPlugin   draws the rigs in the 3D view: the convergence
//                          plane of a DisplayXRCamera, the virtual display of
//                          a DisplayXRDisplay

#pragma once

#include <godot_cpp/classes/editor_export_platform.hpp>
#include <godot_cpp/classes/editor_export_plugin.hpp>
#include <godot_cpp/classes/editor_node3d_gizmo_plugin.hpp>
#include <godot_cpp/classes/editor_plugin.hpp>

namespace godot {

class DisplayXRExportPlugin : public EditorExportPlugin {
	GDCLASS(DisplayXRExportPlugin, EditorExportPlugin);

public:
	String _get_name() const override;
	bool _supports_platform(const Ref<EditorExportPlatform> &p_platform) const override;
	void _export_begin(const PackedStringArray &p_features, bool p_is_debug, const String &p_path, uint32_t p_flags) override;
	void _export_end() override;

	// The manifest's settings (Project Settings > DisplayXR > App Manifest).
	static void register_project_settings();

protected:
	static void _bind_methods() {}

private:
	String export_path;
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

class DisplayXREditorPlugin : public EditorPlugin {
	GDCLASS(DisplayXREditorPlugin, EditorPlugin);

public:
	void _enter_tree() override;
	void _exit_tree() override;

protected:
	static void _bind_methods() {}

private:
	Ref<DisplayXRExportPlugin> export_plugin;
	Ref<DisplayXRGizmoPlugin> gizmo_plugin;
};

} // namespace godot
