extends Node
## Smoke test: runs the sample, switches the display between 2D and 3D a few
## times, and checks that the render target follows the mode.
##
##   Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
##
## Exit code 0 = pass, 1 = a check failed, 2 = DisplayXR did not start.
## SMOKE_WAIT_FRAMES (environment) sets the frames between switches.

const SWITCHES := 4

var wait_frames := 120

var xr: XRInterface
var frame := 0
var switches := 0
var mode_events := 0
var failures := PackedStringArray()


func _ready() -> void:
	var wait := OS.get_environment("SMOKE_WAIT_FRAMES")
	if wait.is_valid_int() and wait.to_int() > 0:
		wait_frames = wait.to_int()
	xr = XRServer.find_interface("DisplayXR")
	if xr == null or not xr.is_initialized():
		print("SMOKE: DisplayXR did not start")
		get_tree().quit(2)
		return
	xr.display_mode_changed.connect(_on_mode_changed)
	xr.display_mode_request_denied.connect(_on_mode_denied)


func _process(_delta: float) -> void:
	if xr == null:
		return
	frame += 1
	if frame % wait_frames != 0:
		return

	var info: Dictionary = xr.get_display_info()
	var is_3d: bool = xr.is_display_3d()
	var views: int = info.get("view_count", 0)
	print("SMOKE: frame ", frame, ": ", "3D" if is_3d else "2D", ", render ", info.get("render_size"), ", ", views, " view(s)")
	if views != (2 if is_3d else 1):
		failures.append("frame %d: %s mode with %d view(s)" % [frame, "3D" if is_3d else "2D", views])

	if switches >= SWITCHES:
		if mode_events < SWITCHES:
			failures.append("%d mode change event(s) for %d request(s)" % [mode_events, SWITCHES])
		for f in failures:
			print("SMOKE: FAIL ", f)
		print("SMOKE: ", "PASS" if failures.is_empty() else "FAIL")
		get_tree().quit(0 if failures.is_empty() else 1)
		return

	switches += 1
	print("SMOKE: requesting ", "2D" if is_3d else "3D")
	xr.request_display_mode(not is_3d)


func _on_mode_changed(is_3d: bool) -> void:
	mode_events += 1
	print("SMOKE: display is now ", "3D" if is_3d else "2D")


func _on_mode_denied(requested_3d: int, reason: int) -> void:
	# 7 = the window is hidden (covered by another window): the runtime keeps
	# the request and applies it when the window is seen again.
	if reason == 7:
		print("SMOKE: request deferred, the window is hidden")
		return
	failures.append("request for %s denied (reason %d)" % ["3D" if requested_3d else "2D", reason])
