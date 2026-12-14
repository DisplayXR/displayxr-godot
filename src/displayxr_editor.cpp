// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "displayxr_editor.h"

#include "displayxr_editor_check.h"
#include "displayxr_rig.h"
#include "dxr_common.h"
#include "dxr_settings.h"

#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/dir_access.hpp>
#include <godot_cpp/classes/editor_interface.hpp>
#include <godot_cpp/classes/editor_node3d_gizmo.hpp>
#include <godot_cpp/classes/editor_selection.hpp>
#include <godot_cpp/classes/editor_toaster.hpp>
#include <godot_cpp/classes/editor_undo_redo_manager.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/gd_extension_manager.hpp>
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/classes/menu_button.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/popup_menu.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/resource_loader.hpp>
#include <godot_cpp/classes/resource_uid.hpp>
#include <godot_cpp/classes/standard_material3d.hpp>
#include <godot_cpp/classes/xr_origin3d.hpp>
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
const char *SETTING_REGISTER = "displayxr/app_manifest/register_on_export";
const char *SETTING_NAME = "displayxr/app_manifest/name";
const char *SETTING_ID = "displayxr/app_manifest/id";
const char *SETTING_CATEGORY = "displayxr/app_manifest/category";
const char *SETTING_DISPLAY_MODE = "displayxr/app_manifest/display_mode";
const char *SETTING_DESCRIPTION = "displayxr/app_manifest/description";
const char *SETTING_ICON = "displayxr/app_manifest/icon";
const char *SETTING_ICON_3D = "displayxr/app_manifest/icon_3d";
const char *SETTING_ICON_3D_LAYOUT = "displayxr/app_manifest/icon_3d_layout";

// Spec limits.
constexpr int64_t MANIFEST_NAME_MAX = 64;
constexpr int64_t MANIFEST_ID_MAX = 32;
constexpr int64_t MANIFEST_DESCRIPTION_MAX = 256;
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
	for (int64_t i = 0; i < lower.length() && id.length() < MANIFEST_ID_MAX; i++) {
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

// p_source (PNG, JPEG, WebP, SVG, ...) as PNG bytes; empty if it cannot be read.
PackedByteArray icon_png(const String &p_source) {
	Ref<Image> image;
	if (p_source.get_extension().to_lower() == "svg") {
		const PackedByteArray svg = FileAccess::get_file_as_bytes(p_source);
		image.instantiate();
		if (svg.is_empty() || image->load_svg_from_buffer(svg) != OK) {
			return PackedByteArray();
		}
		const int shorter = std::min(image->get_width(), image->get_height());
		if (shorter > 0 && shorter != ICON_SIZE && image->load_svg_from_buffer(svg, (float)ICON_SIZE / shorter) != OK) {
			return PackedByteArray();
		}
	} else {
		image = Image::load_from_file(p_source);
	}
	if (image.is_null() || image->is_empty()) {
		return PackedByteArray();
	}
	return image->save_png_to_buffer();
}

// Writes p_bytes unless the file already holds them. The DisplayXR shell keeps
// the icons of the apps it lists open, so a rebuild with the same icon must
// not touch them (Godot's own write then retries a locked file for a second).
bool write_if_changed(const String &p_path, const PackedByteArray &p_bytes) {
	if (FileAccess::file_exists(p_path) && FileAccess::get_file_as_bytes(p_path) == p_bytes) {
		return true;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
	return file.is_valid() && file->store_buffer(p_bytes);
}

// What a manifest says, read once per export from the project settings.
struct ManifestFields {
	String name;
	String id;
	String category;
	String display_mode;
	String description;
	PackedByteArray icon; // PNG
	PackedByteArray icon_3d; // PNG, only with icon (spec 6)
	String icon_3d_layout;
};

ManifestFields read_manifest_fields(const String &p_exe) {
	ManifestFields fields;
	const String project_name = String(dxr::get_setting("application/config/name", String())).strip_edges();
	const String name = setting_string(SETTING_NAME);
	fields.name = clip(name.is_empty() ? (project_name.is_empty() ? p_exe : project_name) : name, MANIFEST_NAME_MAX);
	fields.id = setting_string(SETTING_ID);
	if (!fields.id.is_empty() && !DisplayXRExportPlugin::is_valid_app_id(fields.id)) {
		dxr::log_warn("app manifest: id '", fields.id, "' is not lowercase letters, digits and '-' (at most 32); using one made from the project name.");
		fields.id = String();
	}
	if (fields.id.is_empty()) {
		fields.id = make_app_id(project_name.is_empty() ? p_exe : project_name);
	}
	fields.category = setting_string(SETTING_CATEGORY);
	fields.display_mode = setting_string(SETTING_DISPLAY_MODE);
	fields.description = setting_string(SETTING_DESCRIPTION);
	if (fields.description.is_empty()) {
		fields.description = String(dxr::get_setting("application/config/description", String())).strip_edges();
	}
	fields.description = clip(fields.description, MANIFEST_DESCRIPTION_MAX);

	String icon = setting_string(SETTING_ICON);
	if (icon.is_empty()) {
		icon = String(dxr::get_setting("application/config/icon", String())).strip_edges();
	}
	if (!icon.is_empty()) {
		fields.icon = icon_png(icon);
		if (fields.icon.is_empty()) {
			dxr::log_warn("app manifest: could not read the icon ", icon, ".");
		}
	}
	const String icon_3d = setting_string(SETTING_ICON_3D);
	if (!icon_3d.is_empty()) {
		if (fields.icon.is_empty()) {
			// Spec 6: a 3D icon without the 2D one rejects the whole manifest.
			dxr::log_warn("app manifest: the 3D icon needs a 2D icon as well; writing the manifest without it.");
		} else {
			fields.icon_3d = icon_png(icon_3d);
			if (fields.icon_3d.is_empty()) {
				dxr::log_warn("app manifest: could not read the 3D icon ", icon_3d, ".");
			}
		}
	}
	fields.icon_3d_layout = setting_string(SETTING_ICON_3D_LAYOUT);
	return fields;
}

// Writes <p_base>.displayxr.json and its icons (<p_base>.png, <p_base>_sbs.png)
// into p_dir; icon paths in the manifest are relative to it. p_exe_path is
// set for a registered manifest (spec 2.2) and empty for the one next to the
// executable. Returns the manifest's path, empty if it could not be written.
String write_manifest(const String &p_dir, const String &p_base, const ManifestFields &p_fields, const String &p_exe_path) {
	// Optional fields are written only when set and not the spec's default.
	Dictionary manifest;
	manifest["schema_version"] = 1;
	manifest["name"] = p_fields.name;
	if (!p_fields.id.is_empty()) {
		manifest["id"] = p_fields.id;
	}
	manifest["type"] = "3d";
	if (!p_exe_path.is_empty()) {
		manifest["exe_path"] = p_exe_path;
	}
	if (!p_fields.category.is_empty() && p_fields.category != "app") {
		manifest["category"] = p_fields.category;
	}
	if (!p_fields.display_mode.is_empty() && p_fields.display_mode != "auto") {
		manifest["display_mode"] = p_fields.display_mode;
	}
	if (!p_fields.description.is_empty()) {
		manifest["description"] = p_fields.description;
	}
	if (!p_fields.icon.is_empty()) {
		const String icon_name = p_base + String(".png");
		if (write_if_changed(p_dir.path_join(icon_name), p_fields.icon)) {
			manifest["icon"] = icon_name;
		} else {
			dxr::log_warn("app manifest: could not write the icon ", p_dir.path_join(icon_name), ".");
		}
	}
	if (!p_fields.icon_3d.is_empty() && manifest.has("icon")) {
		const String icon_3d_name = p_base + String("_sbs.png");
		if (write_if_changed(p_dir.path_join(icon_3d_name), p_fields.icon_3d)) {
			manifest["icon_3d"] = icon_3d_name;
			if (!p_fields.icon_3d_layout.is_empty() && p_fields.icon_3d_layout != "sbs-lr") {
				manifest["icon_3d_layout"] = p_fields.icon_3d_layout;
			}
		} else {
			dxr::log_warn("app manifest: could not write the 3D icon ", p_dir.path_join(icon_3d_name), ".");
		}
	}

	const String manifest_path = p_dir.path_join(p_base + String(".displayxr.json"));
	Ref<FileAccess> file = FileAccess::open(manifest_path, FileAccess::WRITE);
	if (file.is_null() || !file->store_string(JSON::stringify(manifest, "  ", false) + "\n")) {
		dxr::log_error("could not write the app manifest ", manifest_path, ".");
		return String();
	}
	return manifest_path;
}

// The DisplayXR shell's file name rule, as the Unity plugin applies it: every
// character outside [A-Za-z0-9._-] becomes '_', one per UTF-16 unit, so an app
// name gives the same file name from every engine.
String sanitize_basename(const String &p_name) {
	String out;
	for (int64_t i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') {
			out += String::chr(c);
		} else {
			out += c > 0xFFFF ? "__" : "_";
		}
	}
	return out;
}

enum class Registration {
	THIS_EXE, // a rebuild into the same folder: refresh it
	STALE, // its exe is gone, or it cannot be read: replace it
	OTHER_APP, // another exe that exists: leave it alone
};

Registration classify_registration(const String &p_manifest, const String &p_exe, String &r_registered_exe) {
	r_registered_exe = String();
	Ref<JSON> json;
	json.instantiate();
	if (json->parse(FileAccess::get_file_as_string(p_manifest)) != OK) {
		return Registration::STALE;
	}
	const Variant data = json->get_data();
	if (data.get_type() != Variant::DICTIONARY) {
		return Registration::STALE;
	}
	const Variant exe_path = Dictionary(data).get("exe_path", Variant());
	if (exe_path.get_type() != Variant::STRING) {
		return Registration::STALE;
	}
	r_registered_exe = exe_path;
	const String registered = r_registered_exe.replace("\\", "/").simplify_path();
	if (registered.is_empty() || !registered.is_absolute_path()) {
		return Registration::STALE;
	}
	// Windows paths ignore case.
	if (registered.nocasecmp_to(p_exe.replace("\\", "/").simplify_path()) == 0) {
		return Registration::THIS_EXE;
	}
	return FileAccess::file_exists(registered) || DirAccess::dir_exists_absolute(registered) ? Registration::OTHER_APP : Registration::STALE;
}

// Registered mode (manifest spec 2.2), as the Unity plugin's "Register with
// DisplayXR": %LOCALAPPDATA%\DisplayXR\apps\<name>.displayxr.json with
// exe_path, so launchers list the export wherever it lives. The file is named
// after the app, so one that is already there may belong to another app of
// that name or to the same app installed elsewhere (the shell's "Browse for
// app" writes there too): it is refreshed when it points at this exe,
// replaced when its exe is gone, and otherwise left alone.
void register_app(const String &p_exe_path, const ManifestFields &p_fields) {
	const String local_app_data = OS::get_singleton()->get_environment("LOCALAPPDATA");
	if (local_app_data.is_empty()) {
		dxr::log_warn("app registration: %LOCALAPPDATA% is not set; the export is not registered.");
		return;
	}
	const String dir = local_app_data.replace("\\", "/").path_join("DisplayXR/apps");
	if (DirAccess::make_dir_recursive_absolute(dir) != OK) {
		dxr::log_warn("app registration: could not create ", dir, "; the export is not registered.");
		return;
	}
	const String base = sanitize_basename(p_fields.name);
	if (base.is_empty()) {
		dxr::log_warn("app registration: the app name gives an empty file name; the export is not registered.");
		return;
	}
	const String manifest_path = dir.path_join(base + String(".displayxr.json"));
	// Forward slashes, as the Unity plugin writes it.
	const String exe = p_exe_path.replace("\\", "/");
	if (FileAccess::file_exists(manifest_path)) {
		String registered;
		switch (classify_registration(manifest_path, exe, registered)) {
			case Registration::OTHER_APP:
				dxr::log_warn("app registration: ", manifest_path, " already registers ", registered,
						"; left it unchanged, so this export is not registered. Delete that file to register this export instead, or give this app another name.");
				return;
			case Registration::STALE:
				dxr::log_info("app registration: ", manifest_path, " registered ",
						registered.is_empty() ? String("no exe that can be read") : registered + String(", which no longer exists"),
						"; replacing it with this export.");
				break;
			case Registration::THIS_EXE:
				break;
		}
	}
	const String written = write_manifest(dir, base, p_fields, exe);
	if (!written.is_empty()) {
		dxr::log_info("registered the export with DisplayXR: ", written, ".");
	}
}

} // namespace

void DisplayXRExportPlugin::register_project_settings() {
	dxr::add_setting(SETTING_MANIFEST, true);
	dxr::add_setting(SETTING_REGISTER, false);
	dxr::add_setting(SETTING_NAME, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "Project name");
	dxr::add_setting(SETTING_ID, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "From the project name");
	dxr::add_setting(SETTING_CATEGORY, String("app"), PROPERTY_HINT_ENUM_SUGGESTION, "app,demo,tool,test");
	dxr::add_setting(SETTING_DISPLAY_MODE, String("auto"), PROPERTY_HINT_ENUM_SUGGESTION, "auto,2d,3d");
	dxr::add_setting(SETTING_DESCRIPTION, String(), PROPERTY_HINT_PLACEHOLDER_TEXT, "Project description");
	dxr::add_setting(SETTING_ICON, String(), PROPERTY_HINT_FILE, "*.png,*.jpg,*.jpeg,*.webp,*.svg");
	dxr::add_setting(SETTING_ICON_3D, String(), PROPERTY_HINT_FILE, "*.png,*.jpg,*.jpeg,*.webp,*.svg");
	dxr::add_setting(SETTING_ICON_3D_LAYOUT, String("sbs-lr"), PROPERTY_HINT_ENUM, "sbs-lr,sbs-rl,tb,bt");
}

bool DisplayXRExportPlugin::is_valid_app_id(const String &p_id) {
	if (p_id.is_empty() || p_id.length() > MANIFEST_ID_MAX) {
		return false;
	}
	for (int64_t i = 0; i < p_id.length(); i++) {
		const char32_t c = p_id[i];
		const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!alnum && (i == 0 || c != '-')) {
			return false;
		}
	}
	return true;
}

String DisplayXRExportPlugin::_get_name() const {
	return "DisplayXR app manifest";
}

bool DisplayXRExportPlugin::_supports_platform(const Ref<EditorExportPlatform> &p_platform) const {
	return p_platform.is_valid() && p_platform->get_os_name() == "Windows";
}

void DisplayXRExportPlugin::_export_begin(const PackedStringArray &p_features, bool p_is_debug, const String &p_path, uint32_t p_flags) {
	// The project check's errors, as warnings: they never stop the export.
	DisplayXRProjectCheck::log_export_issues();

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
	const bool write = (bool)dxr::get_setting(SETTING_MANIFEST, true);
	const bool register_export = (bool)dxr::get_setting(SETTING_REGISTER, false);
	if (path.is_empty() || (!write && !register_export)) {
		return;
	}
	const String exe = path.get_file().get_basename();
	const ManifestFields fields = read_manifest_fields(exe);
	if (write) {
		const String written = write_manifest(path.get_base_dir(), exe, fields, String());
		if (!written.is_empty()) {
			dxr::log_info("wrote the app manifest ", written, ".");
		}
	}
	if (register_export) {
		register_app(path, fields);
	}
}

// ---------------------------------------------------------------------------
// DisplayXRAndroidExportPlugin
// ---------------------------------------------------------------------------

String DisplayXRAndroidExportPlugin::_get_name() const {
	return "DisplayXR Android";
}

bool DisplayXRAndroidExportPlugin::_supports_platform(const Ref<EditorExportPlatform> &p_platform) const {
	return p_platform.is_valid() && p_platform->get_os_name() == "Android";
}

bool DisplayXRAndroidExportPlugin::exports_openxr() const {
	constexpr int XR_MODE_OPENXR = 1; // xr_features/xr_mode: Regular, OpenXR
	return (int)get_option("xr_features/xr_mode") == XR_MODE_OPENXR;
}

PackedStringArray DisplayXRAndroidExportPlugin::_get_android_dependencies(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const {
	PackedStringArray dependencies;
	if (exports_openxr()) {
		dependencies.push_back(OPENXR_LOADER);
		if (!find_client_library().is_empty()) {
			dependencies.push_back(ANDROIDX_STARTUP);
		}
	}
	return dependencies;
}

PackedStringArray DisplayXRAndroidExportPlugin::_get_android_libraries(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const {
	PackedStringArray libraries;
	if (exports_openxr()) {
		const String client = find_client_library();
		if (!client.is_empty()) {
			libraries.push_back(client);
		}
	}
	return libraries;
}

String DisplayXRAndroidExportPlugin::_get_android_manifest_element_contents(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const {
	if (!exports_openxr()) {
		return String();
	}
	// Android 11+ package visibility: the app sees the DisplayXR runtime (both
	// of its packages) and its service only if it declares them. The OpenXR
	// loader's own manifest adds the runtime broker and the OpenXR service.
	return String("    <queries>\n") +
			String("        <package android:name=\"org.freedesktop.monado.openxr_runtime.in_process\" />\n") +
			String("        <package android:name=\"org.freedesktop.monado.openxr_runtime.out_of_process\" />\n") +
			String("        <intent>\n") +
			String("            <action android:name=\"org.freedesktop.monado.ipc.CONNECT\" />\n") +
			String("        </intent>\n") +
			String("    </queries>\n");
}

String DisplayXRAndroidExportPlugin::_get_android_manifest_application_element_contents(const Ref<EditorExportPlatform> &p_platform, bool p_debug) const {
	if (!exports_openxr()) {
		return String();
	}
	// The runtime's service hosts the compositor and the display processor.
	// In process they would run in the game, which needs the game to bind its
	// own surface (XR_DXR_android_surface_binding) and to see the display
	// vendor's packages; the runtime's guide puts such apps on the service.
	return String("        <meta-data android:name=\"com.displayxr.force_ipc\" android:value=\"true\" />\n");
}

int DisplayXRAndroidExportPlugin::effective_min_sdk(const String &p_min_sdk) {
	const String min_sdk = p_min_sdk.strip_edges();
	if (!min_sdk.is_empty()) {
		return (int)min_sdk.to_int();
	}
	const String method = dxr::get_setting("rendering/renderer/rendering_method.mobile", String("mobile"));
	const String driver = dxr::get_setting("rendering/rendering_device/driver.android", String("vulkan"));
	const bool vulkan = (method == "mobile" || method == "forward_plus") && driver == "vulkan";
	return vulkan ? GODOT_VULKAN_MIN_SDK : GODOT_MIN_SDK;
}

String DisplayXRAndroidExportPlugin::find_client_library() {
	const String folder = DisplayXREditorPlugin::get_addon_path("android");
	if (!DirAccess::dir_exists_absolute(folder)) {
		return String(); // the addon ships without it
	}
	const PackedStringArray files = DirAccess::get_files_at(folder);
	String newest;
	for (int64_t i = 0; i < files.size(); i++) {
		const String &file = files[i];
		// DisplayXR-Client-<version>.aar; version strings sort by naturalnocasecmp.
		if (file.begins_with("DisplayXR-Client") && file.get_extension().to_lower() == "aar" &&
				(newest.is_empty() || file.naturalnocasecmp_to(newest) > 0)) {
			newest = file;
		}
	}
	return newest.is_empty() ? String() : folder.path_join(newest);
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
// Adding a rig: the DisplayXR menu and the Scene dock's right-click menu
// ---------------------------------------------------------------------------

namespace {

const char *TOOL_MENU_CHECK = "DisplayXR Project Check...";

void toast(const String &p_message, EditorToaster::Severity p_severity = EditorToaster::SEVERITY_INFO) {
	if (EditorToaster *toaster = EditorInterface::get_singleton()->get_editor_toaster()) {
		toaster->push_toast(p_message, p_severity);
	}
}

Node *first_selected(const Dictionary &p_data) {
	const Array nodes = p_data.get("selected_nodes", Array());
	return nodes.is_empty() ? nullptr : Object::cast_to<Node>(nodes[0]);
}

} // namespace

void DisplayXRSceneMenuPlugin::_get_menu_options(const TypedDictionary<StringName, Variant> &p_data) {
	add_context_menu_item("Add DisplayXR Camera-Centric Rig", callable_mp(this, &DisplayXRSceneMenuPlugin::add_camera_rig),
			DisplayXREditorPlugin::get_class_icon("DisplayXRCamera"));
	add_context_menu_item("Add DisplayXR Display-Centric Rig", callable_mp(this, &DisplayXRSceneMenuPlugin::add_display_rig),
			DisplayXREditorPlugin::get_class_icon("DisplayXRDisplay"));
}

void DisplayXRSceneMenuPlugin::add_camera_rig(const Dictionary &p_data) {
	DisplayXREditorPlugin::add_rig(DisplayXREditorPlugin::RIG_CAMERA, first_selected(p_data));
}

void DisplayXRSceneMenuPlugin::add_display_rig(const Dictionary &p_data) {
	DisplayXREditorPlugin::add_rig(DisplayXREditorPlugin::RIG_DISPLAY, first_selected(p_data));
}

Node *DisplayXREditorPlugin::add_rig(RigKind p_kind, Node *p_target) {
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorSelection *selection = editor->get_selection();
	Node *root = editor->get_edited_scene_root();

	// Every rig value stays the node's own default, as in the Unity plugin's
	// rig menu items.
	DisplayXRRig *rig = nullptr;
	if (p_kind == RIG_CAMERA) {
		rig = memnew(DisplayXRCamera);
		rig->set_name("DisplayXRCamera");
	} else {
		rig = memnew(DisplayXRDisplay);
		rig->set_name("DisplayXRDisplay");
	}

	if (!root) {
		// No scene open: the rig becomes one. Godot keeps no undo step for a
		// new scene root from a plugin.
		XROrigin3D *origin = memnew(XROrigin3D);
		origin->set_name("XROrigin3D");
		origin->add_child(rig);
		rig->set_owner(origin);
		editor->add_root_node(origin);
		selection->clear();
		selection->add_node(rig);
		editor->edit_node(rig);
		return rig;
	}

	Node *target = p_target;
	if (!target) {
		const TypedArray<Node> selected = selection->get_top_selected_nodes();
		target = selected.is_empty() ? root : Object::cast_to<Node>(selected[0]);
	}
	if (!target || (target != root && !root->is_ancestor_of(target))) {
		target = root;
	}
	// A rig node belongs under an XROrigin3D: on one, or on a camera under one
	// (a second rig beside the first), only the rig node is added.
	Node *parent = Object::cast_to<XROrigin3D>(target);
	if (!parent && target != root && Object::cast_to<XRCamera3D>(target)) {
		parent = Object::cast_to<XROrigin3D>(target->get_parent());
	}
	Node *added = rig;
	if (!parent) {
		XROrigin3D *origin = memnew(XROrigin3D);
		origin->set_name("XROrigin3D");
		origin->add_child(rig);
		added = origin;
		parent = target;
	}

	EditorUndoRedoManager *undo_redo = editor->get_editor_undo_redo();
	undo_redo->create_action(p_kind == RIG_CAMERA ? "Add DisplayXR Camera-Centric Rig" : "Add DisplayXR Display-Centric Rig",
			UndoRedo::MERGE_DISABLE, root);
	undo_redo->add_do_method(parent, "add_child", added, true);
	undo_redo->add_do_method(added, "set_owner", root);
	if (added != rig) {
		undo_redo->add_do_method(rig, "set_owner", root);
	}
	undo_redo->add_do_reference(added);
	undo_redo->add_undo_method(parent, "remove_child", added);
	undo_redo->add_do_method(selection, "clear");
	undo_redo->add_do_method(selection, "add_node", rig);
	undo_redo->add_do_method(editor, "edit_node", rig);
	undo_redo->commit_action();
	return rig;
}

void DisplayXREditorPlugin::add_rig_to_main_scene() {
	EditorInterface *editor = EditorInterface::get_singleton();
	const String scene = ResourceUID::ensure_path(String(dxr::get_setting("application/run/main_scene", String())));
	if (scene.is_empty() || !ResourceLoader::get_singleton()->exists(scene)) {
		toast("Set Project Settings > Application > Run > Main Scene first.", EditorToaster::SEVERITY_WARNING);
		return;
	}
	editor->open_scene_from_path(scene);
	Node *root = editor->get_edited_scene_root();
	if (!root || root->get_scene_file_path() != scene) {
		toast(String("Could not open ") + scene + String("."), EditorToaster::SEVERITY_ERROR);
		return;
	}
	editor->set_main_screen_editor("3D");
	if (add_rig(RIG_CAMERA, root)) {
		toast(String("Added a camera-centric rig to ") + scene + String(". Save the scene to keep it."));
	}
}

String DisplayXREditorPlugin::get_addon_path(const String &p_file) {
	// Wherever the addon folder was copied to.
	const PackedStringArray loaded = GDExtensionManager::get_singleton()->get_loaded_extensions();
	for (int64_t i = 0; i < loaded.size(); i++) {
		if (loaded[i].get_file() == "displayxr.gdextension") {
			return loaded[i].get_base_dir().path_join(p_file);
		}
	}
	return String("res://addons/displayxr").path_join(p_file);
}

Ref<Texture2D> DisplayXREditorPlugin::get_class_icon(const String &p_class) {
	const String path = get_addon_path("icons/" + p_class + ".svg");
	ResourceLoader *loader = ResourceLoader::get_singleton();
	Ref<Texture2D> icon;
	if (loader->exists(path)) {
		icon = loader->load(path);
	}
	return icon;
}

// ---------------------------------------------------------------------------
// DisplayXREditorPlugin
// ---------------------------------------------------------------------------

void DisplayXREditorPlugin::_enter_tree() {
	export_plugin.instantiate();
	add_export_plugin(export_plugin);
	android_export_plugin.instantiate();
	add_export_plugin(android_export_plugin);
	gizmo_plugin.instantiate();
	add_node_3d_gizmo_plugin(gizmo_plugin);

	// The DisplayXR menu in the 3D editor's toolbar.
	menu = memnew(MenuButton);
	menu->set_text("DisplayXR");
	menu->set_switch_on_hover(true);
	PopupMenu *popup = menu->get_popup();
	popup->add_item("Add Camera-Centric Rig", MENU_ADD_CAMERA_RIG);
	popup->add_item("Add Display-Centric Rig", MENU_ADD_DISPLAY_RIG);
	popup->add_separator();
	popup->add_item("Project Check...", MENU_PROJECT_CHECK);
	popup->connect("id_pressed", callable_mp(this, &DisplayXREditorPlugin::on_menu_id));
	// On a project's first start the icons are imported after the plugin
	// starts, so they are set when the menu opens.
	popup->connect("about_to_popup", callable_mp(this, &DisplayXREditorPlugin::update_menu_icons));
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, menu);

	scene_menu_plugin.instantiate();
	add_context_menu_plugin(EditorContextMenuPlugin::CONTEXT_SLOT_SCENE_TREE, scene_menu_plugin);

	project_check = memnew(DisplayXRProjectCheck);
	EditorInterface::get_singleton()->get_base_control()->add_child(project_check);
	add_tool_menu_item(TOOL_MENU_CHECK, callable_mp(this, &DisplayXREditorPlugin::open_project_check));
}

void DisplayXREditorPlugin::_exit_tree() {
	remove_tool_menu_item(TOOL_MENU_CHECK);
	if (project_check) {
		project_check->queue_free();
		project_check = nullptr;
	}
	remove_context_menu_plugin(scene_menu_plugin);
	scene_menu_plugin.unref();
	if (menu) {
		remove_control_from_container(CONTAINER_SPATIAL_EDITOR_MENU, menu);
		menu->queue_free();
		menu = nullptr;
	}
	remove_export_plugin(export_plugin);
	export_plugin.unref();
	remove_export_plugin(android_export_plugin);
	android_export_plugin.unref();
	remove_node_3d_gizmo_plugin(gizmo_plugin);
	gizmo_plugin.unref();
}

void DisplayXREditorPlugin::on_menu_id(int64_t p_id) {
	switch (p_id) {
		case MENU_ADD_CAMERA_RIG:
			add_rig(RIG_CAMERA);
			break;
		case MENU_ADD_DISPLAY_RIG:
			add_rig(RIG_DISPLAY);
			break;
		case MENU_PROJECT_CHECK:
			open_project_check();
			break;
		default:
			break;
	}
}

void DisplayXREditorPlugin::update_menu_icons() {
	PopupMenu *popup = menu ? menu->get_popup() : nullptr;
	if (!popup) {
		return;
	}
	popup->set_item_icon(popup->get_item_index(MENU_ADD_CAMERA_RIG), get_class_icon("DisplayXRCamera"));
	popup->set_item_icon(popup->get_item_index(MENU_ADD_DISPLAY_RIG), get_class_icon("DisplayXRDisplay"));
}

void DisplayXREditorPlugin::open_project_check() {
	if (project_check) {
		project_check->open();
	}
}
