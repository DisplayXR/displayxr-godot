// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_settings.h"

#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/variant/dictionary.hpp>

using namespace godot;

namespace dxr {

void add_setting(const char *p_name, const Variant &p_default, PropertyHint p_hint, const String &p_hint_string) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return;
	}
	if (!ps->has_setting(p_name)) {
		ps->set_setting(p_name, p_default);
	}
	ps->set_initial_value(p_name, p_default);
	ps->set_as_basic(p_name, true);
	Dictionary info;
	info["name"] = p_name;
	info["type"] = p_default.get_type();
	info["hint"] = p_hint;
	info["hint_string"] = p_hint_string;
	ps->add_property_info(info);
}

Variant get_setting(const char *p_name, const Variant &p_default) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	return ps ? ps->get_setting(p_name, p_default) : p_default;
}

Variant get_setting_with_override(const char *p_name, const Variant &p_default) {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return p_default;
	}
	if (ps->has_setting(p_name)) {
		return ps->get_setting_with_override(p_name);
	}
	// Not defined: neither by the project nor, yet, by Godot (it would warn).
	// The project can still set an override alone ("<name>.android").
	const String prefix = String(p_name) + ".";
	const TypedArray<Dictionary> properties = ps->get_property_list();
	for (int64_t i = 0; i < properties.size(); i++) {
		const String name = Dictionary(properties[i])["name"];
		if (name.begins_with(prefix) && OS::get_singleton()->has_feature(name.substr(prefix.length()))) {
			return ps->get_setting(name, p_default);
		}
	}
	return p_default;
}

} // namespace dxr
