extends Node
## Auto-convergence check: the sample scene with a DisplayXRAutoConvergence
## under its camera rig. The sample's meshes get collision shapes here, so the
## physics rays (Auto, Depth, Raycast) see them. Prints the node's state once
## a second.
##
##   Godot_v4.8-stable_win64_console.exe --path project res://tests/auto_convergence_test.tscn
##
## Keys, besides the sample's (WASD / QE move the rig):
##   M  next mode: Auto, Depth, Raycast, Target (the spinner)
##   X  reset_convergence() (after a jump)
##   J  jump the rig 4 m back or forward
##   B  drive_stereo_strength on / off

const MODES := ["Auto", "Depth", "Raycast", "Target"]
const SOURCES := ["none", "depth", "raycast", "target"]

var auto_convergence: DisplayXRAutoConvergence
var since_print := 0.0
var jumped := false

@onready var rig: DisplayXRCamera = $Main/XROrigin3D/DisplayXRCamera


func _ready() -> void:
	for mesh in $Main.find_children("*", "MeshInstance3D", true, false):
		mesh.create_trimesh_collision()
	auto_convergence = DisplayXRAutoConvergence.new()
	rig.add_child(auto_convergence)
	auto_convergence.target = auto_convergence.get_path_to($Main/Spinner)
	print("AUTOCONV: mode ", MODES[auto_convergence.mode], ", rig convergence ", rig.convergence_distance, " m")


func _process(delta: float) -> void:
	since_print += delta
	if since_print < 1.0:
		return
	since_print = 0.0
	var ac := auto_convergence
	print("AUTOCONV: %s src=%s %s conv %.2f -> %.2f m (rig %.2f, authored %.2f) strength %.2f (authored %.2f) disparity near %.2f / far %.2f %% caps %.2f / %.2f %% samples %d/%d conf %.2f" % [
		MODES[ac.mode], SOURCES[ac.get_source()],
		"holding" if ac.is_holding() else ("driving" if ac.is_driving() else "idle"),
		ac.get_convergence_distance(), ac.get_target_convergence_distance(),
		rig.convergence_distance, ac.get_authored_convergence_distance(),
		ac.get_stereo_strength(), ac.get_authored_ipd_factor(),
		ac.get_near_disparity_percent(), ac.get_far_disparity_percent(),
		ac.get_front_cap_percent(), ac.get_behind_cap_percent(),
		ac.get_valid_samples(), ac.get_total_samples(), ac.get_confidence()])


func _unhandled_input(event: InputEvent) -> void:
	if not (event is InputEventKey and event.pressed and not event.echo):
		return
	match event.keycode:
		KEY_M:
			auto_convergence.mode = ((auto_convergence.mode + 1) % MODES.size()) as DisplayXRAutoConvergence.Mode
			print("AUTOCONV: mode ", MODES[auto_convergence.mode])
		KEY_X:
			auto_convergence.reset_convergence()
			print("AUTOCONV: reset_convergence()")
		KEY_J:
			rig.position.z += -4.0 if jumped else 4.0
			jumped = not jumped
			print("AUTOCONV: jumped to z = ", rig.position.z, " (press X to follow it fast)")
		KEY_B:
			auto_convergence.drive_stereo_strength = not auto_convergence.drive_stereo_strength
			print("AUTOCONV: drive_stereo_strength ", auto_convergence.drive_stereo_strength)
