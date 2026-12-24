// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Project settings the plugin adds (Project Settings > DisplayXR).

#pragma once

#include <godot_cpp/core/property_info.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/variant.hpp>

namespace dxr {

// Adds a setting with its default and editor hint. A value the project
// already has is kept.
void add_setting(const char *p_name, const godot::Variant &p_default, godot::PropertyHint p_hint = godot::PROPERTY_HINT_NONE,
		const godot::String &p_hint_string = godot::String());

// The setting's value, or p_default when the project has none.
godot::Variant get_setting(const char *p_name, const godot::Variant &p_default);

// The same with the project's feature overrides ("<name>.android"), as Godot
// reads its own settings. Not for every frame.
godot::Variant get_setting_with_override(const char *p_name, const godot::Variant &p_default);

} // namespace dxr
