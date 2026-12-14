// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Editor only. DisplayXRProjectCheck: the project check dialog (Project >
// Tools > DisplayXR Project Check, and the DisplayXR menu in the 3D editor).
// It lists the settings and scene setup DisplayXR needs, one row each, with a
// Fix button where the fix is a setting change (undoable, saved at once). The
// rules follow the Unity plugin's project validation, for what applies to
// Godot, and the checks the plugin makes at run time.
//
// A rule only reads; a fix runs only from its button. An export logs the
// failing errors as warnings and goes on, as a Unity build does.

#pragma once

#include <godot_cpp/classes/accept_dialog.hpp>
#include <godot_cpp/variant/dictionary.hpp>

#include <vector>

namespace godot {

class Label;
class VBoxContainer;

class DisplayXRProjectCheck : public AcceptDialog {
	GDCLASS(DisplayXRProjectCheck, AcceptDialog);

public:
	enum Status {
		STATUS_NOT_APPLICABLE,
		STATUS_PASS,
		STATUS_INFO,
		STATUS_WARNING,
		STATUS_ERROR,
	};

	// One rule's result.
	struct Finding {
		String title;
		String explanation; // why the rule exists
		Status status = STATUS_PASS;
		String detail;
		// What Fix does; empty when there is no fix. The fix is one of:
		String fix_text;
		Dictionary fix_settings; // project settings to set (name -> value)
		bool fix_adds_rig = false; // open the main scene and add a camera-centric rig
		String fix_url; // a web page to open
	};

	DisplayXRProjectCheck();

	// Every rule, worst first.
	static std::vector<Finding> evaluate();
	// Each failing error as a warning in the output (for exports).
	static void log_export_issues();

	// Checks the project again and shows the dialog.
	void open();

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

private:
	void refresh();
	void apply_fix(int p_index);
	void on_custom_action(const StringName &p_action);
	void on_settings_changed();

	Label *summary = nullptr;
	VBoxContainer *rows = nullptr;
	std::vector<Finding> findings;
};

} // namespace godot
