// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_editor.h"

#include "displayxr_rig.h"
#include "dxr_common.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/editor_node3d_gizmo.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/standard_material3d.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/math.hpp>

#include <algorithm>
#include <cmath>

using namespace godot;

// ---------------------------------------------------------------------------
// DisplayXRExportPlugin: the app manifest
// (displayxr-runtime docs/specs/runtime/displayxr-app-manifest.md)
// ---------------------------------------------------------------------------

namespace {

const char *SETTING_MANIFEST = "displayxr/app_manifest/write_on_export";
const char *SETTING_NAME = "displayxr/app_manifest/name";
const char *SETTING_ID = "displayxr/app_manifest/id";
const char *SETTING_CATEGORY = "displayxr/app_manifest/category";
const char *SETTING_DISPLAY_MODE = "displayxr/app_manifest/display_mode";
const char *SETTING_DESCRIPTION = "displayxr/app_manifest/description";
const char *SETTING_ICON = "displayxr/app_manifest/icon";
const char *SETTING_ICON_3D = "displayxr/app_manifest/icon_3d";
const char *SETTING_ICON_3D_LAYOUT = "displayxr/app_manifest/icon_3d_layout";

// Spec limits.
constexpr int64_t NAME_MAX = 64;
constexpr int64_t ID_MAX = 32;
constexpr int64_t DESCRIPTION_MAX = 256;
// Recommended icon size; an SVG is drawn with its shorter side this long.
constexpr int ICON_SIZE = 512;

String setting_string(const char *p_name) {
	return String(dxr::get_setting(p_name, String())).strip_edges();
}

String clip(const String &p_text, int64_t p_max) {
	return p_text.length() > p_max ? p_text.substr(0, p_max) : p_text;
}

// Spec 3.4: lowercase letters, digits and '-', 1-32 characters, starting
// with a letter or a digit. Other characters become one '-'.
String make_app_id(const String &p_from) {
	const String lower = p_from.to_lower();
	String id;
	for (int64_t i = 0; i < lower.length() && id.length() < ID_MAX; i++) {
		const char32_t c = lower[i];
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			id += String::chr(c);
		} else if (!id.is_empty() && !id.ends_with("-")) {
			id += "-";
		}
	}
	while (id.ends_with("-")) {
		id = id.substr(0, id.length() - 1);
	}
	return id;
}

// Writes p_source (PNG, JPEG, WebP, SVG, ...) as a PNG.
bool write_icon(const String &p_source, const String &p_dest) {
	Ref<Image> image;
	if (p_source.get_extension().to_lower() == "svg") {
		const PackedByteArray svg = FileAccess::get_file_as_bytes(p_source);
		image.instantiate();
		if (svg.is_empty() || image->load_svg_from_buffer(svg) != OK) {
			return false;
		}
		const int shorter = std::min(image->get_width(), image->get_height());
		if (shorter > 0 && shorter != ICON_SIZE && image->load_svg_from_buffer(svg, (float)ICON_SIZE / shorter) != OK) {
			return false;
		}
	} else {
		image = Image::load_from_file(p_source);
	}
	return image.is_valid() && !image->is_empty() && image->save_png(p_dest) == OK;
}

} // namespace

void DisplayXRExportPlugin::register_project_settings() {
	dxr::add_setting(SETTING_MANIFEST, true);
	dxr::add_setting(SETTING_NAME, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "Project name");
	dxr::add_setting(SETTING_ID, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "From the project name");
	dxr::add_setting(SETTING_CATEGORY, String("app"), PROPERTY_HINT_ENUM_SUGGESTION, "app,demo,tool,test");
	dxr::add_setting(SETTING_DISPLAY_MODE, String("auto"), PROPERTY_HINT_ENUM_SUGGESTION, "auto,2d,3d");
	dxr::add_setting(SETTING_DESCRIPTION, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "Project description");
	dxr::add_setting(SETTING_ICON, String(), PROPERTY_HINT_FILE, "*.png,*.jpg,*.jpeg,*.webp,*.svg");
	dxr::add_setting(SETTING_ICON_3D, String(), PROPERTY_HINT_FILE, "*.png,*.jpg,*.jpeg,*.webp,*.svg");
	dxr::add_setting(SETTING_ICON_3D_LAYOUT, String("sbs-lr"), PROPERTY_HINT_ENUM, "sbs-lr,sbs-rl,tb,bt");
}

String DisplayXRExportPlugin::_get_name() const {
	return "DisplayXR app manifest";
}

bool DisplayXRExportPlugin::_supports_platform(const Ref<EditorExportPlatform> &p_platform) const {
	return p_platform.is_valid() && p_platform->get_os_name() == "Windows";
}

void DisplayXRExportPlugin::_export_begin(const PackedStringArray &p_features, bool p_is_debug, const String &p_path, uint32_t p_flags) {
	// A pack-only (.pck / .zip) export has no executable to list.
	export_path = String();
	if (p_path.get_extension().to_lower() != "exe") {
		return;
	}
	export_path = p_path.is_relative_path() ? ProjectSettings::get_singleton()->globalize_path("res://" + p_path) : p_path;
}

void DisplayXRExportPlugin::_export_end() {
	const String path = export_path;
	export_path = String();
	if (path.is_empty() || !(bool)dxr::get_setting(SETTING_MANIFEST, true)) {
		return;
	}
	const String dir = path.get_base_dir();
	const String exe = path.get_file().get_basename();
	const String project_name = String(dxr::get_setting("application/config/name", String())).strip_edges();

	// Optional fields are written only when set and not the spec's default.
	Dictionary manifest;
	manifest["schema_version"] = 1;
	String name = setting_string(SETTING_NAME);
	name = clip(name.is_empty() ? (project_name.is_empty() ? exe : project_name) : name, NAME_MAX);
	manifest["name"] = name;
	String id = setting_string(SETTING_ID);
	if (!id.is_empty() && make_app_id(id) != id) {
		dxr::log_warn("app manifest: id '", id, "' is not lowercase letters, digits and '-' (at most 32); using one made from the project name.");
		id = String();
	}
	if (id.is_empty()) {
		id = make_app_id(project_name.is_empty() ? exe : project_name);
	}
	if (!id.is_empty()) {
		manifest["id"] = id;
	}
	manifest["type"] = "3d";
	const String category = setting_string(SETTING_CATEGORY);
	if (!category.is_empty() && category != "app") {
		manifest["category"] = category;
	}
	const String display_mode = setting_string(SETTING_DISPLAY_MODE);
	if (!display_mode.is_empty() && display_mode != "auto") {
		manifest["display_mode"] = display_mode;
	}
	String description = setting_string(SETTING_DESCRIPTION);
	if (description.is_empty()) {
		description = String(dxr::get_setting("application/config/description", String())).strip_edges();
	}
	if (!description.is_empty()) {
		manifest["description"] = clip(description, DESCRIPTION_MAX);
	}

	// Icons sit next to the manifest; their paths in it are relative to it.
	String icon = setting_string(SETTING_ICON);
	if (icon.is_empty()) {
		icon = String(dxr::get_setting("application/config/icon", String())).strip_edges();
	}
	const String icon_name = exe + String(".png");
	if (!icon.is_empty()) {
		if (write_icon(icon, dir.path_join(icon_name))) {
			manifest["icon"] = icon_name;
		} else {
			dxr::log_warn("app manifest: could not write the icon from ", icon, ".");
		}
	}
	const String icon_3d = setting_string(SETTING_ICON_3D);
	if (!icon_3d.is_empty()) {
		const String icon_3d_name = exe + String("_sbs.png");
		if (!manifest.has("icon")) {
			// Spec 6: a 3D icon without the 2D one rejects the whole manifest.
			dxr::log_warn("app manifest: the 3D icon needs a 2D icon as well; writing the manifest without it.");
		} else if (write_icon(icon_3d, dir.path_join(icon_3d_name))) {
			manifest["icon_3d"] = icon_3d_name;
			const String layout = setting_string(SETTING_ICON_3D_LAYOUT);
			if (!layout.is_empty() && layout != "sbs-lr") {
				manifest["icon_3d_layout"] = layout;
			}
		} else {
			dxr::log_warn("app manifest: could not write the 3D icon from ", icon_3d, ".");
		}
	}

	const String manifest_path = dir.path_join(exe + String(".displayxr.json"));
	Ref<FileAccess> file = FileAccess::open(manifest_path, FileAccess::WRITE);
	if (file.is_null()) {
		dxr::log_error("could not write the app manifest ", manifest_path, ".");
		return;
	}
	file->store_string(JSON::stringify(manifest, "  ", false) + "\n");
	dxr::log_info("wrote the app manifest ", manifest_path, ".");
}

// ---------------------------------------------------------------------------
// DisplayXRGizmoPlugin
// ---------------------------------------------------------------------------

namespace {

// A rectangle in the XY plane at depth p_z, plus lines from p_apex to its
// corners (the view from the eye point to the rectangle).
void add_frame(PackedVector3Array &r_lines, float p_width, float p_height, float p_z, const Vector3 &p_apex) {
	const float x = p_width * 0.5f;
	const float y = p_height * 0.5f;
	const Vector3 corners[4] = { Vector3(-x, -y, p_z), Vector3(x, -y, p_z), Vector3(x, y, p_z), Vector3(-x, y, p_z) };
	for (int i = 0; i < 4; i++) {
		r_lines.push_back(corners[i]);
		r_lines.push_back(corners[(i + 1) % 4]);
		r_lines.push_back(p_apex);
		r_lines.push_back(corners[i]);
	}
}

} // namespace

DisplayXRGizmoPlugin::DisplayXRGizmoPlugin() {
	create_material("convergence", Color(0.3f, 0.8f, 1.0f));
	create_material("display", Color(1.0f, 0.6f, 0.2f));
}

String DisplayXRGizmoPlugin::_get_gizmo_name() const {
	return "DisplayXR";
}

bool DisplayXRGizmoPlugin::_has_gizmo(Node3D *p_node) const {
	return Object::cast_to<DisplayXRRig>(p_node) != nullptr;
}

void DisplayXRGizmoPlugin::_redraw(const Ref<EditorNode3DGizmo> &p_gizmo) {
	p_gizmo->clear();
	// The editor runs no session, so the display is the default 16:9 one.
	PackedVector3Array lines;
	Node3D *node = p_gizmo->get_node_3d();
	if (const DisplayXRCamera *camera = Object::cast_to<DisplayXRCamera>(node)) {
		// The convergence plane: what sits on the display surface.
		const float distance = camera->get_convergence_distance();
		if (distance <= 0.0f) {
			return; // At infinity.
		}
		const float height = 2.0f * distance * std::tan(0.5f * (float)Math::deg_to_rad(camera->get_vertical_fov()));
		add_frame(lines, height * dxr::DEFAULT_DISPLAY_ASPECT, height, -distance, Vector3());
		p_gizmo->add_lines(lines, get_material("convergence", p_gizmo));
	} else if (const DisplayXRDisplay *display = Object::cast_to<DisplayXRDisplay>(node)) {
		// The virtual display, seen from the nominal viewer.
		const float set_height = display->get_virtual_display_height();
		const float height = set_height > 0.0f ? set_height : dxr::DEFAULT_DISPLAY_HEIGHT_M;
		const float viewer_z = height * dxr::DEFAULT_VIEWER_DISTANCE_M / dxr::DEFAULT_DISPLAY_HEIGHT_M;
		add_frame(lines, height * dxr::DEFAULT_DISPLAY_ASPECT, height, 0.0f, Vector3(0.0f, 0.0f, viewer_z));
		p_gizmo->add_lines(lines, get_material("display", p_gizmo));
	}
}

// ---------------------------------------------------------------------------
// DisplayXREditorPlugin
// ---------------------------------------------------------------------------

void DisplayXREditorPlugin::_enter_tree() {
	export_plugin.instantiate();
	add_export_plugin(export_plugin);
	gizmo_plugin.instantiate();
	add_node_3d_gizmo_plugin(gizmo_plugin);
}

void DisplayXREditorPlugin::_exit_tree() {
	remove_export_plugin(export_plugin);
	export_plugin.unref();
	remove_node_3d_gizmo_plugin(gizmo_plugin);
	gizmo_plugin.unref();
}
