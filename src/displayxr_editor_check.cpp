// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_editor_check.h"

#include "displayxr_editor.h"
#include "dxr_common.h"
#include "dxr_runtime.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/button.hpp>
#include <godot_cpp/classes/class_db_singleton.hpp>
#include <godot_cpp/classes/config_file.hpp>
#include <godot_cpp/classes/dir_access.hpp>
#include <godot_cpp/classes/editor_interface.hpp>
#include <godot_cpp/classes/editor_undo_redo_manager.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/font.hpp>
#include <godot_cpp/classes/h_box_container.hpp>
#include <godot_cpp/classes/h_separator.hpp>
#include <godot_cpp/classes/label.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/packed_scene.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/resource_loader.hpp>
#include <godot_cpp/classes/scene_state.hpp>
#include <godot_cpp/classes/scroll_container.hpp>
#include <godot_cpp/classes/texture_rect.hpp>
#include <godot_cpp/classes/theme.hpp>
#include <godot_cpp/classes/v_box_container.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <algorithm>

using namespace godot;

namespace {

using Finding = DisplayXRProjectCheck::Finding;

const char *RUNTIME_RELEASES_URL = "https://github.com/DisplayXR/displayxr-runtime/releases/latest";

// The plugin's own settings (displayxr_interface.cpp, displayxr_editor.cpp).
const char *SETTING_MOVE_TO_DISPLAY = "displayxr/window/move_to_display";
const char *SETTING_FULLSCREEN = "displayxr/window/fullscreen_on_display";
const char *SETTING_DISABLE_VSYNC = "displayxr/rendering/disable_vsync";
const char *SETTING_PER_MONITOR_DPI = "displayxr/window/per_monitor_dpi_aware";
const char *SETTING_APP_ID = "displayxr/app_manifest/id";

// Godot's enum values for its settings.
constexpr int64_t FORM_FACTOR_HEAD_MOUNTED = 0;
constexpr int64_t VIEW_CONFIGURATION_MONO = 0;
constexpr int64_t VIEW_CONFIGURATION_STEREO = 1;
constexpr int64_t THREAD_MODEL_SAFE = 1;
constexpr int64_t THREAD_MODEL_SEPARATE = 2;
constexpr int64_t VSYNC_DISABLED = 0;

bool get_bool(const char *p_name, bool p_default) {
	return (bool)dxr::get_setting(p_name, p_default);
}

int64_t get_int(const char *p_name, int64_t p_default) {
	return (int64_t)dxr::get_setting(p_name, p_default);
}

String get_string(const char *p_name, const String &p_default) {
	return String(dxr::get_setting(p_name, p_default)).strip_edges();
}

// What every rule reads once.
struct Context {
	bool openxr = false; // XR > OpenXR > Enabled: Godot's OpenXR module path
	bool compatibility = false; // the Compatibility renderer
	Ref<ConfigFile> presets; // export_presets.cfg, null if the project has none
	PackedStringArray preset_sections; // "preset.0", "preset.1", ...

	// Export presets whose platform name starts with p_platform.
	PackedStringArray find_presets(const String &p_platform) const {
		PackedStringArray found;
		for (int64_t i = 0; i < preset_sections.size(); i++) {
			if (String(presets->get_value(preset_sections[i], "platform", String())).begins_with(p_platform)) {
				found.push_back(preset_sections[i]);
			}
		}
		return found;
	}
};

Finding make(const char *p_title, const char *p_explanation) {
	Finding finding;
	finding.title = p_title;
	finding.explanation = p_explanation;
	return finding;
}

void fail(Finding &r_finding, DisplayXRProjectCheck::Status p_status, const String &p_detail) {
	r_finding.status = p_status;
	r_finding.detail = p_detail;
}

void not_applicable(Finding &r_finding, const String &p_detail) {
	r_finding.status = DisplayXRProjectCheck::STATUS_NOT_APPLICABLE;
	r_finding.detail = p_detail;
}

void add_fix(Finding &r_finding, const String &p_text, const char *p_setting, const Variant &p_value) {
	r_finding.fix_text = p_text;
	r_finding.fix_settings[p_setting] = p_value;
}

// ---- Both paths ------------------------------------------------------------

Finding check_xr_shaders(const Context &p_context) {
	Finding f = make("XR shaders",
			"Godot compiles the shaders that draw both eye views in one pass only with XR > Shaders > Enabled on. Both paths to the runtime need them.");
	if (get_bool("xr/shaders/enabled", false)) {
		f.detail = "XR > Shaders > Enabled is on.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, "XR > Shaders > Enabled is off: Godot cannot draw the two views, so the game runs in 2D.");
	add_fix(f, "Turn on XR > Shaders > Enabled", "xr/shaders/enabled", true);
	return f;
}

Finding check_render_thread(const Context &p_context) {
	Finding f = make("Render thread",
			"The plugin's frame hooks run on Godot's main thread. DisplayXR does not start when Godot renders on a separate thread.");
	// With feature overrides, as Godot reads it.
	const int64_t model = (int64_t)ProjectSettings::get_singleton()->get_setting_with_override("rendering/driver/threads/thread_model");
	if (model != THREAD_MODEL_SEPARATE) {
		f.detail = "Rendering > Driver > Thread Model is Safe.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, "Rendering > Driver > Thread Model is Separate: DisplayXR does not start and the game runs in 2D.");
	add_fix(f, "Set Rendering > Driver > Thread Model to Safe", "rendering/driver/threads/thread_model", THREAD_MODEL_SAFE);
	return f;
}

Finding check_low_processor_mode(const Context &p_context) {
	Finding f = make("Low processor mode",
			"In low processor mode Godot draws a frame only when something on screen changes. DisplayXR needs a new frame every display refresh to follow the viewer's eyes.");
	if (!get_bool("application/run/low_processor_mode", false)) {
		f.detail = "Application > Run > Low Processor Mode is off.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, "Application > Run > Low Processor Mode is on: the 3D views stop following the viewer while nothing in the scene moves.");
	add_fix(f, "Turn off Application > Run > Low Processor Mode", "application/run/low_processor_mode", false);
	return f;
}

Finding check_vsync(const Context &p_context) {
	Finding f = make("V-Sync while DisplayXR runs",
			"While DisplayXR runs, the runtime paces Godot's frames (xrWaitFrame). Godot's own V-Sync on top of it can halve the frame rate, so the plugin turns it off while DisplayXR runs (DisplayXR > Rendering > Disable V-Sync).");
	if (get_bool(SETTING_DISABLE_VSYNC, true)) {
		f.detail = "The plugin turns V-Sync off while DisplayXR runs.";
		return f;
	}
	if (get_int("display/window/vsync/vsync_mode", 1) == VSYNC_DISABLED) {
		f.detail = "V-Sync is off in the project.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, "DisplayXR > Rendering > Disable V-Sync is off and Godot's V-Sync is on: the frame rate can drop to half the display's.");
	add_fix(f, "Turn on DisplayXR > Rendering > Disable V-Sync", SETTING_DISABLE_VSYNC, true);
	return f;
}

Finding check_window(const Context &p_context) {
	Finding f = make("Game window on the 3D display",
			"At start the plugin moves the game window to the 3D display and makes it fullscreen there (DisplayXR > Window). The 3D image is right only on the 3D display.");
	const bool move = get_bool(SETTING_MOVE_TO_DISPLAY, true);
	const bool fullscreen = get_bool(SETTING_FULLSCREEN, true);
	if (move && fullscreen) {
		f.detail = "The plugin moves the window to the 3D display and makes it fullscreen.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_INFO,
			!move ? String("DisplayXR > Window > Move To Display is off: the window opens where Godot puts it, and the player moves it to the 3D display.")
				  : String("DisplayXR > Window > Fullscreen On Display is off: the window keeps its size on the 3D display."));
	f.fix_text = "Turn on DisplayXR > Window > Move To Display and Fullscreen On Display";
	f.fix_settings[SETTING_MOVE_TO_DISPLAY] = true;
	f.fix_settings[SETTING_FULLSCREEN] = true;
	return f;
}

Finding check_dpi_awareness(const Context &p_context) {
	Finding f = make("Per-monitor DPI awareness",
			"Godot makes the game only system DPI aware. On a 3D display with another scale than the main monitor, Windows then stretches the window, and a stretched weave no longer lines up with the display's lenses.");
	if (get_bool(SETTING_PER_MONITOR_DPI, true)) {
		f.detail = "The plugin makes the game per-monitor DPI aware.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, "DisplayXR > Window > Per Monitor DPI Aware is off: on a desktop with mixed scales the 3D image can be stretched.");
	add_fix(f, "Turn on DisplayXR > Window > Per Monitor DPI Aware", SETTING_PER_MONITOR_DPI, true);
	return f;
}

Finding check_object_picking(const Context &p_context) {
	Finding f = make("Physics object picking",
			"With object picking on, the rig picks with the stereo views while DisplayXR runs, so CollisionObject3D input_event and mouse_entered / mouse_exited keep working in 3D.");
	if (get_bool("physics/common/enable_object_picking", true)) {
		f.detail = "Physics > Common > Enable Object Picking is on.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_INFO, "Physics > Common > Enable Object Picking is off: CollisionObject3D nodes get no mouse events. Fine if the game does not use them.");
	add_fix(f, "Turn on Physics > Common > Enable Object Picking", "physics/common/enable_object_picking", true);
	return f;
}

// ---- The plugin's own session (XR > OpenXR > Enabled off) -------------------

Finding check_renderer(const Context &p_context) {
	Finding f = make("Renderer",
			"The plugin's own session (XR > OpenXR > Enabled off) needs Forward+ or Mobile: it renders through Godot's RenderingDevice. On Godot's OpenXR module any renderer works, Compatibility included.");
	const String method = get_string("rendering/renderer/rendering_method", "forward_plus");
	if (p_context.openxr) {
		f.detail = String("Godot's OpenXR module path: any renderer (") + method + String(").");
		return f;
	}
	if (!p_context.compatibility) {
		f.detail = String("The plugin's own session on ") + method + String(".");
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, "The Compatibility renderer with XR > OpenXR > Enabled off: the plugin's own session cannot start, so the game runs in 2D.");
	add_fix(f, "Turn on XR > OpenXR > Enabled, so DisplayXR runs on Godot's OpenXR module with this renderer", "xr/openxr/enabled", true);
	return f;
}

Finding check_driver(const Context &p_context) {
	Finding f = make("Rendering driver on Windows",
			"The plugin's own session shares Godot's Direct3D 12 device with the runtime. Godot's OpenXR module works on Vulkan and Direct3D 12 alike.");
	const String driver = get_string("rendering/rendering_device/driver.windows", "d3d12");
	if (p_context.compatibility) {
		not_applicable(f, "The Compatibility renderer does not use it.");
		return f;
	}
	if (p_context.openxr) {
		f.detail = String("Godot's OpenXR module path: ") + driver + String(".");
		return f;
	}
	if (driver == "d3d12") {
		f.detail = "Direct3D 12.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, String("Rendering > Rendering Device > Driver (Windows) is ") + driver + String(": the plugin's own session needs d3d12, so the game runs in 2D."));
	add_fix(f, "Set Rendering > Rendering Device > Driver (Windows) to d3d12", "rendering/rendering_device/driver.windows", String("d3d12"));
	return f;
}

// ---- Godot's OpenXR module (XR > OpenXR > Enabled on) -----------------------

Finding check_gl_driver(const Context &p_context) {
	Finding f = make("OpenGL driver on Windows",
			"Godot's OpenXR module runs on OpenGL, not on ANGLE (OpenGL ES over Direct3D 11).");
	if (!p_context.openxr || !p_context.compatibility) {
		not_applicable(f, "Only for the Compatibility renderer on Godot's OpenXR module.");
		return f;
	}
	const String driver = get_string("rendering/gl_compatibility/driver.windows", "opengl3");
	if (driver != "opengl3_angle") {
		f.detail = driver + String(".");
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, "Rendering > GL Compatibility > Driver (Windows) is opengl3_angle: Godot's OpenXR module does not start on ANGLE, so the game runs in 2D.");
	add_fix(f, "Set Rendering > GL Compatibility > Driver (Windows) to opengl3", "rendering/gl_compatibility/driver.windows", String("opengl3"));
	return f;
}

Finding check_view_configuration(const Context &p_context) {
	Finding f = make("OpenXR view configuration",
			"DisplayXR renders a stereo pair: the session runs PRIMARY_STEREO and submits exactly two views.");
	if (!p_context.openxr) {
		not_applicable(f, "Only for Godot's OpenXR module.");
		return f;
	}
	const int64_t value = get_int("xr/openxr/view_configuration", VIEW_CONFIGURATION_STEREO);
	if (value == VIEW_CONFIGURATION_STEREO) {
		f.detail = "Stereo.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, String("XR > OpenXR > View Configuration is not Stereo: Godot would ask the runtime for ") + (value == VIEW_CONFIGURATION_MONO ? "one view." : "more than two views."));
	add_fix(f, "Set XR > OpenXR > View Configuration to Stereo", "xr/openxr/view_configuration", VIEW_CONFIGURATION_STEREO);
	return f;
}

Finding check_form_factor(const Context &p_context) {
	Finding f = make("OpenXR form factor",
			"The plugin's own session asks the runtime for a head-mounted system; Godot's OpenXR module should ask for the same.");
	if (!p_context.openxr) {
		not_applicable(f, "Only for Godot's OpenXR module.");
		return f;
	}
	if (get_int("xr/openxr/form_factor", FORM_FACTOR_HEAD_MOUNTED) == FORM_FACTOR_HEAD_MOUNTED) {
		f.detail = "Head Mounted.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, "XR > OpenXR > Form Factor is Handheld, which DisplayXR is not used with.");
	add_fix(f, "Set XR > OpenXR > Form Factor to Head Mounted", "xr/openxr/form_factor", FORM_FACTOR_HEAD_MOUNTED);
	return f;
}

Finding check_startup_alert(const Context &p_context) {
	Finding f = make("OpenXR startup alert",
			"On a machine without the runtime, Godot's OpenXR module fails to start and the game goes on in 2D. With the startup alert on, an error box comes first.");
	if (!p_context.openxr) {
		not_applicable(f, "Only for Godot's OpenXR module.");
		return f;
	}
	if (!get_bool("xr/openxr/startup_alert", true)) {
		f.detail = "XR > OpenXR > Startup Alert is off.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, "XR > OpenXR > Startup Alert is on: without DisplayXR the game shows an OpenXR error box before it runs in 2D.");
	add_fix(f, "Turn off XR > OpenXR > Startup Alert", "xr/openxr/startup_alert", false);
	return f;
}

// ---- Scene ------------------------------------------------------------------

struct FoundRig {
	String path; // from the scene root
	bool auto_start = true;
	bool under_origin = true;
};

// The rig nodes of a scene, instanced scenes included.
void find_rigs(const Ref<SceneState> &p_state, const String &p_prefix, int p_depth, std::vector<FoundRig> &r_rigs) {
	if (p_state.is_null() || p_depth > 16) {
		return;
	}
	ClassDBSingleton *classes = ClassDBSingleton::get_singleton();
	const int32_t count = p_state->get_node_count();
	for (int32_t i = 0; i < count; i++) {
		const String local = String(p_state->get_node_path(i)).trim_prefix("./");
		const String path = local == "." ? p_prefix : (p_prefix.is_empty() ? local : p_prefix.path_join(local));
		const StringName type = p_state->get_node_type(i);
		if (type == StringName()) {
			// An instanced scene: its nodes are in its own state.
			const Ref<PackedScene> instance = p_state->get_node_instance(i);
			if (instance.is_valid()) {
				find_rigs(instance->get_state(), path, p_depth + 1, r_rigs);
			}
			continue;
		}
		if (!classes->is_parent_class(type, "DisplayXRRig")) {
			continue;
		}
		FoundRig rig;
		rig.path = path.is_empty() ? String(p_state->get_node_name(i)) : path;
		for (int32_t j = 0; j < p_state->get_node_property_count(i); j++) {
			if (p_state->get_node_property_name(i, j) == StringName("auto_start")) {
				rig.auto_start = p_state->get_node_property_value(i, j);
			}
		}
		// The parent, when it is a node of this scene of a known type.
		const NodePath parent = p_state->get_node_path(i, true);
		for (int32_t k = 0; k < count; k++) {
			if (k != i && p_state->get_node_path(k) == parent) {
				const StringName parent_type = p_state->get_node_type(k);
				rig.under_origin = parent_type == StringName() || classes->is_parent_class(parent_type, "XROrigin3D");
				break;
			}
		}
		r_rigs.push_back(rig);
	}
}

Finding check_main_scene(const Context &p_context) {
	Finding f = make("Rig in the main scene",
			"DisplayXR starts when a DisplayXRCamera or DisplayXRDisplay with auto_start on enters the scene, under an XROrigin3D. Without one the game renders as an ordinary 2D game.");
	const String main_scene = get_string("application/run/main_scene", String());
	if (main_scene.is_empty()) {
		fail(f, DisplayXRProjectCheck::STATUS_WARNING, "No main scene is set (Application > Run > Main Scene).");
		return f;
	}
	ResourceLoader *loader = ResourceLoader::get_singleton();
	Ref<PackedScene> scene;
	if (loader->exists(main_scene)) {
		scene = loader->load(main_scene, "PackedScene");
	}
	if (scene.is_null()) {
		fail(f, DisplayXRProjectCheck::STATUS_WARNING, String("Could not load the main scene ") + main_scene + String("."));
		return f;
	}
	const String file = scene->get_path().get_file();
	std::vector<FoundRig> rigs;
	find_rigs(scene->get_state(), String(), 0, rigs);
	if (rigs.empty()) {
		fail(f, DisplayXRProjectCheck::STATUS_WARNING, file + String(" has no DisplayXRCamera or DisplayXRDisplay: the game starts in 2D unless a script adds one."));
		f.fix_text = String("Open ") + file + String(" and add a camera-centric rig (XROrigin3D with a DisplayXRCamera) at its root");
		f.fix_adds_rig = true;
		return f;
	}
	for (const FoundRig &rig : rigs) {
		if (!rig.under_origin) {
			fail(f, DisplayXRProjectCheck::STATUS_WARNING, rig.path + String(" in ") + file + String(" is not under an XROrigin3D."));
			return f;
		}
	}
	for (const FoundRig &rig : rigs) {
		if (rig.auto_start) {
			f.detail = rig.path + String(" in ") + file + String(".");
			return f;
		}
	}
	fail(f, DisplayXRProjectCheck::STATUS_INFO, String("Every rig in ") + file + String(" has auto_start off: DisplayXR starts when a script calls start() on one."));
	return f;
}

// 2D in the main scene that Godot does not draw into stereo views.
struct PlainUi {
	struct Item {
		String path; // from the main scene ("" for its root)
		String shown;
		String parent; // path of the parent node
		bool top = false; // the parent is not a CanvasItem
	};
	std::vector<Item> layers; // CanvasLayers on the root canvas, not DisplayXRWindowUI
	std::vector<Item> controls; // Controls and Node2Ds on the root canvas, in scene order
	PackedStringArray views; // XRCamera3Ds (a rig's views)
	// visible as a scene sets it, by path from the main scene, also on a node
	// inside an instance (which that instance's scan then reads). The
	// outermost scene's value wins, as when Godot instances them.
	Dictionary visible;
};

// A SceneState path ("." for the root, "./A/B", or "A/B" for a node added
// under an instance's own children) as "", "A/B".
String scene_path(const String &p_path) {
	return p_path == "." ? String() : p_path.trim_prefix("./");
}

// Every node of a scene by its scene_path.
Dictionary index_scene(const Ref<SceneState> &p_state) {
	Dictionary index;
	for (int32_t k = 0; k < p_state->get_node_count(); k++) {
		index[scene_path(String(p_state->get_node_path(k)))] = k;
	}
	return index;
}

// Node p_node's class; for an instanced node, the class of the instanced
// scene's root.
StringName node_type(const Ref<SceneState> &p_state, int32_t p_node, int p_depth) {
	const StringName type = p_state->get_node_type(p_node);
	if (type != StringName() || p_depth > 16) {
		return type;
	}
	const Ref<PackedScene> instance = p_state->get_node_instance(p_node);
	if (instance.is_null()) {
		return StringName();
	}
	const Ref<SceneState> inner = instance->get_state();
	return inner.is_valid() && inner->get_node_count() > 0 ? node_type(inner, 0, p_depth + 1) : StringName();
}

// The class of the node at p_path (scene_path form) in p_state, looking
// into instanced scenes for nodes this scene does not list itself (an
// instance's own children) or lists without a class (an instance's child
// whose properties this scene changes). Empty if unknown.
StringName type_in_scene(const Ref<SceneState> &p_state, const Dictionary &p_index, const String &p_path, int p_depth) {
	if (p_state.is_null() || p_depth > 16) {
		return StringName();
	}
	const Variant found = p_index.get(p_path, Variant());
	if (found.get_type() == Variant::INT) {
		const StringName type = node_type(p_state, (int32_t)(int64_t)found, p_depth);
		if (type != StringName()) {
			return type;
		}
	}
	// The deepest instanced node above p_path, then the rest of the path in
	// its scene.
	for (String up = p_path; !up.is_empty();) {
		up = up.contains("/") ? up.get_base_dir() : String();
		const Variant above = p_index.get(up, Variant());
		if (above.get_type() != Variant::INT) {
			continue;
		}
		const int32_t node = (int32_t)(int64_t)above;
		const Ref<PackedScene> instance = p_state->get_node_instance(node);
		if (instance.is_null()) {
			if (p_state->get_node_type(node) == StringName()) {
				continue; // an instance's child listed for its changes
			}
			return StringName(); // a plain node that does not list this child
		}
		const Ref<SceneState> inner = instance->get_state();
		if (inner.is_null()) {
			return StringName();
		}
		const String rest = up.is_empty() ? p_path : p_path.substr(up.length() + 1);
		return type_in_scene(inner, index_scene(inner), rest, p_depth + 1);
	}
	return StringName();
}

// p_off_root: the scene's root is not on the root viewport's canvas (it is
// under a CanvasLayer or a Viewport of the outer scene).
void find_plain_ui(const Ref<SceneState> &p_state, const String &p_prefix, int p_depth, bool p_off_root, bool p_parent_is_canvas_item, PlainUi &r_ui) {
	if (p_state.is_null() || p_depth > 16) {
		return;
	}
	ClassDBSingleton *classes = ClassDBSingleton::get_singleton();
	auto is_a = [&](const StringName &p_type, const char *p_class) {
		return p_type != StringName() && classes->is_parent_class(p_type, p_class);
	};
	const Dictionary index = index_scene(p_state);
	const int32_t count = p_state->get_node_count();
	auto join = [&](const String &p_local) {
		return p_local.is_empty() ? p_prefix : (p_prefix.is_empty() ? p_local : p_prefix.path_join(p_local));
	};
	auto full_path = [&](int32_t p_node) {
		return join(scene_path(String(p_state->get_node_path(p_node))));
	};
	// The visible values this scene sets, before any instance in it is
	// scanned (an instance's changed child is listed after the instance).
	for (int32_t i = 0; i < count; i++) {
		for (int32_t j = 0; j < p_state->get_node_property_count(i); j++) {
			if (p_state->get_node_property_name(i, j) == StringName("visible")) {
				const String path = full_path(i);
				if (!r_ui.visible.has(path)) {
					r_ui.visible[path] = (bool)p_state->get_node_property_value(i, j);
				}
			}
		}
	}
	for (int32_t i = 0; i < count; i++) {
		const String path = full_path(i);
		const String shown = path.is_empty() ? String(p_state->get_node_name(i)) : path;
		// Off the root canvas: a CanvasLayer (its own canvas) or a Viewport
		// (SubViewport, Window: its own canvas too) among this node's
		// ancestors. Node 0's parent is in the outer scene.
		bool off_root = p_off_root;
		bool parent_is_canvas_item = p_parent_is_canvas_item;
		// Node 0's parent is in the outer scene ("" is the main scene's root).
		String parent_path = p_prefix.contains("/") ? p_prefix.get_base_dir() : String();
		if (i > 0) {
			const String parent = scene_path(String(p_state->get_node_path(i, true)));
			parent_path = join(parent);
			parent_is_canvas_item = is_a(type_in_scene(p_state, index, parent, p_depth), "CanvasItem");
			for (String up = parent; !off_root; up = up.contains("/") ? up.get_base_dir() : String()) {
				const StringName type = type_in_scene(p_state, index, up, p_depth);
				off_root = is_a(type, "CanvasLayer") || is_a(type, "Viewport");
				if (up.is_empty()) {
					break;
				}
			}
		}
		if (is_a(p_state->get_node_type(i), "XRCamera3D")) {
			r_ui.views.push_back(path);
		}
		// Hidden by this scene or an outer one (on an instance too).
		if (!(bool)r_ui.visible.get(path, true)) {
			continue;
		}
		if (p_state->get_node_type(i) == StringName()) {
			const Ref<PackedScene> instance = p_state->get_node_instance(i);
			if (instance.is_valid()) {
				find_plain_ui(instance->get_state(), path, p_depth + 1, off_root, parent_is_canvas_item, r_ui);
			}
			continue;
		}
		const StringName type = p_state->get_node_type(i);
		if (is_a(type, "CanvasLayer")) {
			// A custom_viewport draws the layer in another viewport.
			bool custom_viewport = false;
			for (int32_t j = 0; j < p_state->get_node_property_count(i); j++) {
				if (p_state->get_node_property_name(i, j) == StringName("custom_viewport")) {
					const Variant value = p_state->get_node_property_value(i, j);
					custom_viewport = value.get_type() == Variant::NODE_PATH ? !((NodePath)value).is_empty() : value.get_type() != Variant::NIL;
				}
			}
			if (!off_root && !custom_viewport && !is_a(type, "DisplayXRWindowUI")) {
				r_ui.layers.push_back({ path, shown, parent_path, true });
			}
		} else if ((is_a(type, "Control") || is_a(type, "Node2D")) && !off_root) {
			r_ui.controls.push_back({ path, shown, parent_path, !parent_is_canvas_item });
		}
	}
}

String list_some(const PackedStringArray &p_items) {
	constexpr int64_t SHOWN = 3;
	String text;
	for (int64_t i = 0; i < p_items.size() && i < SHOWN; i++) {
		text += (i > 0 ? String(", ") : String()) + p_items[i];
	}
	if (p_items.size() > SHOWN) {
		text += String(" and ") + String::num_int64(p_items.size() - SHOWN) + String(" more");
	}
	return text;
}

Finding check_plain_ui(const Context &p_context) {
	Finding f = make("2D UI in 3D",
			"Godot draws no 2D into the stereo views, so a plain CanvasLayer, and Controls and Node2Ds on the root canvas, are not shown while 3D runs (on the plugin's own session they show in 2D only). UI over the 3D views goes in a DisplayXRWindowUI (or a DisplayXRLocal2D), which the runtime draws on top.");
	const String main_scene = get_string("application/run/main_scene", String());
	ResourceLoader *loader = ResourceLoader::get_singleton();
	if (main_scene.is_empty() || !loader->exists(main_scene)) {
		not_applicable(f, "No main scene to check.");
		return f;
	}
	const Ref<PackedScene> scene = loader->load(main_scene, "PackedScene");
	if (scene.is_null()) {
		not_applicable(f, "No main scene to check.");
		return f;
	}
	PlainUi ui;
	find_plain_ui(scene->get_state(), String(), 0, false, false, ui);
	// A rig's views in a SubViewportContainer are not UI (the rig hides the
	// container while they run). A node with a rig under it is not listed;
	// the items under it are, as if they were at the top.
	auto has_views = [&](const String &p_path) {
		for (int64_t k = 0; k < ui.views.size(); k++) {
			const String &view = ui.views[k];
			if (!view.is_empty() && (p_path.is_empty() || view.begins_with(p_path + String("/")))) {
				return true;
			}
		}
		return false;
	};
	PackedStringArray layers;
	for (const PlainUi::Item &layer : ui.layers) {
		if (!has_views(layer.path)) {
			layers.push_back(layer.shown);
		}
	}
	// Scene order: a parent comes before its children.
	PackedStringArray controls;
	Dictionary reached; // items at the top, or under a reached item with a rig under it
	for (const PlainUi::Item &item : ui.controls) {
		const bool at_top = item.top || ((bool)reached.get(item.parent, false) && has_views(item.parent));
		reached[item.path] = at_top;
		if (at_top && !has_views(item.path)) {
			controls.push_back(item.shown);
		}
	}
	if (layers.is_empty() && controls.is_empty()) {
		return f;
	}
	const String file = scene->get_path().get_file();
	String detail;
	if (!layers.is_empty()) {
		detail += String("CanvasLayer ") + list_some(layers) + String(" in ") + file + String(": change it to a DisplayXRWindowUI to show it in 3D.");
	}
	if (!controls.is_empty()) {
		detail += (detail.is_empty() ? String() : String(" ")) + String("Controls or Node2Ds on the root canvas: ") + list_some(controls) + String(" in ") + file + String("; put them under a DisplayXRWindowUI.");
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, detail);
	return f;
}

// ---- Exports ----------------------------------------------------------------

Finding check_libraries(const Context &p_context) {
	Finding f = make("Plugin libraries",
			"An export carries the DisplayXR library built for its platform and build. Without it the exported game cannot load the plugin's nodes.");
	const String gdextension = DisplayXREditorPlugin::get_addon_path("displayxr.gdextension");
	Ref<ConfigFile> config;
	config.instantiate();
	if (config->load(gdextension) != OK) {
		not_applicable(f, String("Could not read ") + gdextension + String("."));
		return f;
	}
	// Windows always; other platforms when the project exports to them.
	PackedStringArray keys;
	keys.push_back("windows.debug.x86_64");
	keys.push_back("windows.release.x86_64");
	if (!p_context.find_presets("Linux").is_empty()) {
		keys.push_back("linux.debug.x86_64");
		keys.push_back("linux.release.x86_64");
	}
	if (!p_context.find_presets("Android").is_empty()) {
		keys.push_back("android.debug.arm64");
		keys.push_back("android.release.arm64");
	}
	if (!p_context.find_presets("macOS").is_empty()) {
		keys.push_back("macos.debug");
		keys.push_back("macos.release");
	}
	PackedStringArray missing;
	for (int64_t i = 0; i < keys.size(); i++) {
		const String library = config->get_value("libraries", keys[i], String());
		if (library.is_empty()) {
			missing.push_back(keys[i] + String(" (not in ") + gdextension.get_file() + String(")"));
		} else if (library.ends_with(".framework") ? !DirAccess::dir_exists_absolute(library) : !FileAccess::file_exists(library)) {
			missing.push_back(library.get_file()); // a macOS framework is a folder
		}
	}
	if (missing.is_empty()) {
		f.detail = String("Built for ") + String(", ").join(keys) + String(".");
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_ERROR, String("Not built: ") + String(", ").join(missing) +
					String(". Build them before exporting (python -m SCons target=template_release, and platform=... for other platforms)."));
	return f;
}

Finding check_other_platforms(const Context &p_context) {
	Finding f = make("Linux, macOS and Android exports",
			"Outside Windows, DisplayXR runs on Godot's OpenXR module only. The plugin's Android library is built for arm64-v8a only. An Android export needs XR Mode set to OpenXR and a Gradle build: the plugin then adds the OpenXR loader and the manifest entries that let the game reach the DisplayXR runtime.");
	const PackedStringArray linux = p_context.find_presets("Linux");
	const PackedStringArray macos = p_context.find_presets("macOS");
	const PackedStringArray android = p_context.find_presets("Android");
	if (linux.is_empty() && macos.is_empty() && android.is_empty()) {
		not_applicable(f, "No Linux, macOS or Android export preset.");
		return f;
	}
	PackedStringArray problems;
	DisplayXRProjectCheck::Status status = DisplayXRProjectCheck::STATUS_PASS;
	// The setting, or the project's override for the platform.
	const bool base = get_bool("xr/openxr/enabled", false);
	PackedStringArray without_openxr;
	if (!linux.is_empty() && !get_bool("xr/openxr/enabled.linux", get_bool("xr/openxr/enabled.linuxbsd", base))) {
		without_openxr.push_back("Linux");
	}
	if (!macos.is_empty() && !get_bool("xr/openxr/enabled.macos", base)) {
		without_openxr.push_back("macOS");
	}
	if (!android.is_empty() && !get_bool("xr/openxr/enabled.android", get_bool("xr/openxr/enabled.mobile", base))) {
		without_openxr.push_back("Android");
	}
	if (!without_openxr.is_empty()) {
		problems.push_back(String("XR > OpenXR > Enabled is off, so these exports run in 2D: ") + String(", ").join(without_openxr));
		status = DisplayXRProjectCheck::STATUS_WARNING;
	}
	const char *other_abis[] = { "armeabi-v7a", "x86", "x86_64" };
	const bool client_library = !android.is_empty() && !DisplayXRAndroidExportPlugin::find_client_library().is_empty();
	bool android_openxr = false; // an Android preset exports with XR Mode OpenXR
	for (int64_t i = 0; i < android.size(); i++) {
		const String options = android[i] + String(".options");
		const String name = p_context.presets->get_value(android[i], "name", android[i]);
		if (!(bool)p_context.presets->get_value(options, "architectures/arm64-v8a", true)) {
			problems.push_back(String("the Android preset '") + name + String("' does not export arm64-v8a"));
			status = DisplayXRProjectCheck::STATUS_ERROR;
		}
		PackedStringArray others;
		for (const char *abi : other_abis) {
			if ((bool)p_context.presets->get_value(options, String("architectures/") + abi, false)) {
				others.push_back(abi);
			}
		}
		if (!others.is_empty()) {
			problems.push_back(String("the Android preset '") + name + String("' also exports ") + String(", ").join(others) + String(", for which the plugin has no library"));
			status = std::max(status, DisplayXRProjectCheck::STATUS_WARNING);
		}
		// XR Mode Regular exports with --xr-mode off: the game runs in 2D, which
		// a project may want from a second preset.
		if ((int)p_context.presets->get_value(options, "xr_features/xr_mode", 0) != 1) {
			problems.push_back(String("the Android preset '") + name + String("' has XR Features > XR Mode set to Regular, so that export runs in 2D; set it to OpenXR for DisplayXR"));
			status = std::max(status, DisplayXRProjectCheck::STATUS_WARNING);
			continue;
		}
		android_openxr = true;
		// Without a Gradle build Godot adds no dependency, so no OpenXR loader.
		if (!(bool)p_context.presets->get_value(options, "gradle_build/use_gradle_build", false)) {
			problems.push_back(String("the Android preset '") + name + String("' does not use a Gradle build, so the OpenXR loader cannot be added; turn on Gradle Build > Use Gradle Build"));
			status = DisplayXRProjectCheck::STATUS_ERROR;
		}
		// An empty Min SDK is Godot's default, 29 only with Vulkan.
		const String min_sdk = String(p_context.presets->get_value(options, "gradle_build/min_sdk", String())).strip_edges();
		const int effective = DisplayXRAndroidExportPlugin::effective_min_sdk(min_sdk);
		if (client_library && effective < DisplayXRAndroidExportPlugin::CLIENT_MIN_SDK) {
			problems.push_back(String("the Android preset '") + name + String("' exports with Min SDK ") + itos(effective) +
					(min_sdk.is_empty() ? String(" (Godot's default for this renderer)") : String()) +
					String(", but the DisplayXR client library needs ") + itos(DisplayXRAndroidExportPlugin::CLIENT_MIN_SDK) +
					String(" or higher; set Gradle Build > Min SDK"));
			status = DisplayXRProjectCheck::STATUS_ERROR;
		}
	}
	// Works without the library once the DisplayXR app was opened on the device.
	const String no_client_note = android_openxr && !client_library
			? String("Without the DisplayXR client library (DisplayXR-Client-<version>.aar from a runtime release, in ") +
					DisplayXREditorPlugin::get_addon_path("android") + String("), open the DisplayXR app on the device once before running the game.")
			: String();
	if (problems.is_empty()) {
		if (android.is_empty()) {
			f.detail = "Godot's OpenXR module is on.";
		} else if (no_client_note.is_empty()) {
			f.detail = "Godot's OpenXR module is on, and the Android presets export OpenXR builds for arm64-v8a with the DisplayXR client library.";
		} else {
			fail(f, DisplayXRProjectCheck::STATUS_INFO, String("Godot's OpenXR module is on, and the Android presets export OpenXR builds for arm64-v8a. ") + no_client_note);
		}
		return f;
	}
	String detail = String("; ").join(problems) + String(".");
	detail = detail.substr(0, 1).to_upper() + detail.substr(1);
	if (!no_client_note.is_empty()) {
		detail += String(" ") + no_client_note;
	}
	fail(f, status, detail);
	return f;
}

Finding check_manifest_id(const Context &p_context) {
	Finding f = make("App manifest ID",
			"The id in the DisplayXR app manifest a Windows export writes: lowercase letters, digits and '-', at most 32 characters, starting with a letter or a digit.");
	const String id = get_string(SETTING_APP_ID, String());
	if (id.is_empty()) {
		f.detail = "Made from the project name at export.";
		return f;
	}
	if (DisplayXRExportPlugin::is_valid_app_id(id)) {
		f.detail = id + String(".");
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_WARNING, String("'") + id + String("' is not a valid id: the export leaves it out and makes one from the project name."));
	add_fix(f, "Clear DisplayXR > App Manifest > ID (made from the project name)", SETTING_APP_ID, String());
	return f;
}

// ---- This machine -----------------------------------------------------------

Finding check_runtime(const Context &p_context) {
	Finding f = make("DisplayXR runtime on this machine",
			"Without the DisplayXR runtime the game runs as an ordinary 2D app: here when run from the editor, and on any machine without it. With no 3D display attached the runtime shows a simulated one.");
	if (dxr::Runtime::probe()) {
		f.detail = "The active OpenXR runtime is DisplayXR.";
		return f;
	}
	fail(f, DisplayXRProjectCheck::STATUS_INFO, "The active OpenXR runtime is not DisplayXR, or none is installed: the project runs in 2D on this machine.");
	f.fix_text = "Open the DisplayXR runtime's download page";
	f.fix_url = RUNTIME_RELEASES_URL;
	return f;
}

Context make_context() {
	Context context;
	context.openxr = (bool)dxr::get_setting_with_override("xr/openxr/enabled", false);
	context.compatibility = get_string("rendering/renderer/rendering_method", "forward_plus") == "gl_compatibility";
	Ref<ConfigFile> presets;
	presets.instantiate();
	if (FileAccess::file_exists("res://export_presets.cfg") && presets->load("res://export_presets.cfg") == OK) {
		context.presets = presets;
		const PackedStringArray sections = presets->get_sections();
		for (int64_t i = 0; i < sections.size(); i++) {
			// "preset.N"; its options are in "preset.N.options".
			if (sections[i].begins_with("preset.") && sections[i].get_slice_count(".") == 2) {
				context.preset_sections.push_back(sections[i]);
			}
		}
	}
	return context;
}

const char *status_icon(DisplayXRProjectCheck::Status p_status) {
	switch (p_status) {
		case DisplayXRProjectCheck::STATUS_ERROR:
			return "StatusError";
		case DisplayXRProjectCheck::STATUS_WARNING:
			return "StatusWarning";
		case DisplayXRProjectCheck::STATUS_INFO:
			return "NodeInfo";
		case DisplayXRProjectCheck::STATUS_PASS:
			return "StatusSuccess";
		default:
			return "";
	}
}

} // namespace

std::vector<Finding> DisplayXRProjectCheck::evaluate() {
	const Context context = make_context();
	Finding (*const rules[])(const Context &) = {
		check_xr_shaders,
		check_renderer,
		check_driver,
		check_gl_driver,
		check_view_configuration,
		check_form_factor,
		check_startup_alert,
		check_render_thread,
		check_low_processor_mode,
		check_vsync,
		check_window,
		check_dpi_awareness,
		check_main_scene,
		check_plain_ui,
		check_object_picking,
		check_libraries,
		check_other_platforms,
		check_manifest_id,
		check_runtime,
	};
	std::vector<Finding> findings;
	for (auto rule : rules) {
		findings.push_back(rule(context));
	}
	// Worst first; rules of the same status keep their order.
	std::stable_sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) { return a.status > b.status; });
	return findings;
}

void DisplayXRProjectCheck::log_export_issues() {
	for (const Finding &finding : evaluate()) {
		if (finding.status == STATUS_ERROR) {
			dxr::log_warn("project check: ", finding.title, ": ", finding.detail);
		}
	}
}

DisplayXRProjectCheck::DisplayXRProjectCheck() {
	set_title("DisplayXR Project Check");
	set_ok_button_text("Close");
	add_button("Check Again", false, "check_again");
	connect("custom_action", callable_mp(this, &DisplayXRProjectCheck::on_custom_action));

	// Everything wrapped scrolls: before the first layout a wrapped label is
	// next to no width wide, so its minimum height is a character per line,
	// and the dialog would grow to it (past the screen) and stay that tall.
	ScrollContainer *scroll = memnew(ScrollContainer);
	scroll->set_horizontal_scroll_mode(ScrollContainer::SCROLL_MODE_DISABLED);
	add_child(scroll);
	VBoxContainer *content = memnew(VBoxContainer);
	content->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	scroll->add_child(content);
	summary = memnew(Label);
	summary->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	content->add_child(summary);
	rows = memnew(VBoxContainer);
	rows->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	content->add_child(rows);
}

void DisplayXRProjectCheck::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE:
			ProjectSettings::get_singleton()->connect("settings_changed", callable_mp(this, &DisplayXRProjectCheck::on_settings_changed));
			break;
		case NOTIFICATION_EXIT_TREE:
			ProjectSettings::get_singleton()->disconnect("settings_changed", callable_mp(this, &DisplayXRProjectCheck::on_settings_changed));
			break;
		default:
			break;
	}
}

void DisplayXRProjectCheck::open() {
	refresh();
	const float scale = EditorInterface::get_singleton()->get_editor_scale();
	popup_centered_clamped(Vector2i(int32_t(780 * scale), int32_t(600 * scale)), 0.8f);
}

void DisplayXRProjectCheck::on_custom_action(const StringName &p_action) {
	if (p_action == StringName("check_again")) {
		refresh();
	}
}

void DisplayXRProjectCheck::on_settings_changed() {
	// A fix, its undo, or an edit in Project Settings.
	if (is_visible()) {
		refresh();
	}
}

void DisplayXRProjectCheck::refresh() {
	findings = evaluate();

	// The rows are rebuilt; a Fix button may be the one being pressed.
	const TypedArray<Node> old_rows = rows->get_children();
	for (int64_t i = 0; i < old_rows.size(); i++) {
		Node *row = Object::cast_to<Node>(old_rows[i]);
		rows->remove_child(row);
		row->queue_free();
	}

	EditorInterface *editor = EditorInterface::get_singleton();
	const Ref<Theme> theme = editor->get_editor_theme();
	const float scale = editor->get_editor_scale();
	const Ref<Font> bold = theme->get_font("bold", "EditorFonts");
	int errors = 0;
	int warnings = 0;
	int notes = 0;
	for (size_t i = 0; i < findings.size(); i++) {
		const Finding &finding = findings[i];
		errors += finding.status == STATUS_ERROR ? 1 : 0;
		warnings += finding.status == STATUS_WARNING ? 1 : 0;
		notes += finding.status == STATUS_INFO ? 1 : 0;
		if (i > 0) {
			rows->add_child(memnew(HSeparator));
		}

		HBoxContainer *row = memnew(HBoxContainer);
		row->add_theme_constant_override("separation", int32_t(8 * scale));
		TextureRect *icon = memnew(TextureRect);
		icon->set_custom_minimum_size(Vector2(16, 16) * scale);
		icon->set_stretch_mode(TextureRect::STRETCH_KEEP_CENTERED);
		icon->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
		const char *icon_name = status_icon(finding.status);
		if (*icon_name && theme->has_icon(icon_name, "EditorIcons")) {
			icon->set_texture(theme->get_icon(icon_name, "EditorIcons"));
		}
		row->add_child(icon);

		VBoxContainer *text = memnew(VBoxContainer);
		text->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		text->set_tooltip_text(finding.explanation);
		Label *title = memnew(Label);
		title->set_text(finding.title);
		if (bold.is_valid()) {
			title->add_theme_font_override("font", bold);
		}
		title->set_mouse_filter(Control::MOUSE_FILTER_PASS);
		text->add_child(title);
		Label *detail = memnew(Label);
		detail->set_text(finding.detail);
		detail->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
		detail->set_mouse_filter(Control::MOUSE_FILTER_PASS);
		text->add_child(detail);
		row->add_child(text);

		const bool failing = finding.status > STATUS_PASS;
		if (failing && !finding.fix_text.is_empty()) {
			Button *fix = memnew(Button);
			fix->set_text(finding.fix_url.is_empty() ? "Fix" : "Open");
			fix->set_tooltip_text(finding.fix_text);
			fix->set_v_size_flags(Control::SIZE_SHRINK_BEGIN);
			fix->connect("pressed", callable_mp(this, &DisplayXRProjectCheck::apply_fix).bind((int)i));
			row->add_child(fix);
		}
		if (finding.status == STATUS_NOT_APPLICABLE) {
			row->set_modulate(Color(1, 1, 1, 0.5f));
		}
		rows->add_child(row);
	}

	const String path = (bool)dxr::get_setting_with_override("xr/openxr/enabled", false)
			? String("Godot's OpenXR module (XR > OpenXR > Enabled on)")
			: String("the plugin's own session (XR > OpenXR > Enabled off; Windows, Direct3D 12)");
	String counts;
	if (errors + warnings + notes == 0) {
		counts = "Nothing to fix.";
	} else {
		counts = vformat("%d error(s), %d warning(s), %d note(s).", errors, warnings, notes);
	}
	summary->set_text(String("DisplayXR runs on ") + path + String(". ") + counts + String(" Hover a rule for why it matters; Fix changes the setting and saves the project settings (Ctrl+Z undoes it)."));
}

void DisplayXRProjectCheck::apply_fix(int p_index) {
	if (p_index < 0 || p_index >= (int)findings.size()) {
		return;
	}
	// A copy: the fix refreshes the list.
	const Finding finding = findings[p_index];
	if (!finding.fix_url.is_empty()) {
		OS::get_singleton()->shell_open(finding.fix_url);
		return;
	}
	if (finding.fix_adds_rig) {
		// The rig is added to the open scene, which the user then saves.
		hide();
		DisplayXREditorPlugin::add_rig_to_main_scene();
		return;
	}
	if (finding.fix_settings.is_empty()) {
		return;
	}
	ProjectSettings *settings = ProjectSettings::get_singleton();
	EditorUndoRedoManager *undo_redo = EditorInterface::get_singleton()->get_editor_undo_redo();
	undo_redo->create_action(String("DisplayXR: ") + finding.fix_text, UndoRedo::MERGE_DISABLE, settings);
	const Array names = finding.fix_settings.keys();
	for (int64_t i = 0; i < names.size(); i++) {
		const String name = names[i];
		undo_redo->add_do_property(settings, name, finding.fix_settings[name]);
		undo_redo->add_undo_property(settings, name, settings->has_setting(name) ? settings->get_setting(name) : Variant());
	}
	// Saved at once, as Godot's Project Settings dialog does.
	undo_redo->add_do_method(settings, "save");
	undo_redo->add_undo_method(settings, "save");
	undo_redo->commit_action();
	refresh();
}
