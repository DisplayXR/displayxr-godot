extends Node
## Features test: the depth-aware cursor, the display zone and a Local2D
## layer, on the sample scene (made for the simulated display).
##
##   set DXR_PLUGIN_EXCLUSIVE=sim-display
##   Godot_v4.8-stable_win64_console.exe --path project res://tests/features_test.tscn
##
## Steps, FEATURES_WAIT_FRAMES (environment, default 90) frames apart:
##   1. 3D on (requested at start); a DisplayXRLocal2D (orange box, bottom
##      right) is added and must be layered at its rect's window pixels.
##   2. A display zone over the middle of the window: it must be active, the
##      render target smaller on Godot's OpenXR module (the same on the
##      plugin's own session), stereo project / unproject must round-trip
##      inside the zone, and a click at the zone centre must reach a body
##      placed there.
##   3. The zone cleared: the full render target.
##   4. The depth cursor (physics source) over a body in front of the glass:
##      the mouse is moved to the window centre, the runtime must draw the
##      cursor (state LIFTED, cursor_depth_shown_changed(true), OS cursor
##      hidden). Turned off: OS cursor back, cursor_depth_shown_changed(false).
##      Skipped, and said so, when the runtime reports both eyes at one point
##      (nobody in front of a tracked display): the cursor stays on the glass.
##
## Where the runtime presents into a window of its own
## (get_display_info().window is "runtime": on Android, and under Wayland when
## the plugin could not bind the game window), the zone, the Local2D layer and
## the cursor are placed in the game window's pixels (README, Limitations):
## the zone's render size check and the cursor checks are skipped there, and
## said so. Where the 3D image is in the game window, a 0 x 0 render size
## fails. Under Wayland a game can move the mouse only while the pointer is
## over its window, and Godot's warp is not guaranteed there: when the mouse
## did not move, the cursor checks are skipped, and the log says whether the
## pointer was over the window.
##
## Exit code 0 = pass, 1 = a check failed, 2 = DisplayXR did not start.

var wait_frames := 90

var xr: DisplayXRInterface
var frame := 0
var step := 0
var failures := PackedStringArray()
var full_render_size := Vector2i()
var local_2d: DisplayXRLocal2D
var zone := Rect2()
var zone_pixels := Rect2()
var zone_clicks := 0
var shown_events := PackedStringArray()
var cursor_at := Vector2()
var cursor_skipped := false
var pointer_inside := false # the pointer entered the game window (and did not leave)


func _ready() -> void:
	var wait := OS.get_environment("FEATURES_WAIT_FRAMES")
	if wait.is_valid_int() and wait.to_int() > 0:
		wait_frames = wait.to_int()
	xr = DisplayXRInterface.get_singleton()
	if not xr.is_initialized():
		print("FEATURES: DisplayXR did not start")
		get_tree().quit(2)
		return
	xr.cursor_depth_shown_changed.connect(func(shown: bool) -> void: shown_events.append(str(shown)))
	get_window().mouse_entered.connect(func() -> void: pointer_inside = true)
	get_window().mouse_exited.connect(func() -> void: pointer_inside = false)
	# The simulated display starts in 2D; the depth cursor lifts only in 3D.
	xr.call_when_running(func() -> void: xr.request_display_mode(true))


func add_local_2d() -> void:
	# The rect is in fractions of the window, as the box's anchors.
	local_2d = DisplayXRLocal2D.new()
	local_2d.rect = Rect2(0.7, 0.7, 0.25, 0.25)
	var box := ColorRect.new()
	box.color = Color(1.0, 0.55, 0.1)
	box.anchor_left = local_2d.rect.position.x
	box.anchor_top = local_2d.rect.position.y
	box.anchor_right = local_2d.rect.end.x
	box.anchor_bottom = local_2d.rect.end.y
	local_2d.add_child(box)
	add_child(local_2d)


func add_body(point: Vector3, size: float) -> StaticBody3D:
	var body := StaticBody3D.new()
	var shape := CollisionShape3D.new()
	var box := BoxShape3D.new()
	box.size = Vector3.ONE * size
	shape.shape = box
	body.add_child(shape)
	add_child(body)
	body.global_position = point
	return body


func render_size() -> Vector2i:
	return xr.get_display_info().get("render_size", Vector2i())


# The runtime presents into a window of its own, not into the game window.
func runtime_window() -> bool:
	return xr.get_display_info().get("window", "game") == "runtime"


func step_3d() -> void:
	if not xr.is_display_3d():
		failures.append("the display is not in 3D")
	full_render_size = render_size()
	if runtime_window():
		print("FEATURES: the runtime shows the 3D image in a window of its own (", DisplayServer.get_name(), ")")
	elif full_render_size.x <= 0 or full_render_size.y <= 0:
		failures.append("render size %s with the 3D image in the game window" % full_render_size)
	add_local_2d()


func step_local_2d() -> void:
	if not local_2d.is_layered():
		failures.append("DisplayXRLocal2D is not layered (no Local2D layers on this runtime?)")
	else:
		var window := Vector2(get_window().size)
		var expected := Rect2(local_2d.rect.position * window, local_2d.rect.size * window)
		var got := Rect2(local_2d.get_pixel_rect())
		if got.position.distance_to(expected.position) > 1.0 or got.end.distance_to(expected.end) > 1.0:
			failures.append("Local2D pixel rect %s, %s expected" % [got, expected])
	print("FEATURES: Local2D rect ", local_2d.rect, " at ", local_2d.get_pixel_rect(), " px, render ", full_render_size)
	# A quarter of each side, in the window's pixels.
	var window := Vector2(get_window().size)
	zone_pixels = Rect2(window * 0.375, window * 0.25)
	xr.set_display_zone(zone_pixels, 8.0)


func step_zone() -> void:
	if not xr.is_display_zone_active():
		failures.append("the display zone is not active")
		return
	if xr.get_display_zone() != zone_pixels:
		failures.append("get_display_zone() is %s, %s was set" % [xr.get_display_zone(), zone_pixels])
	# The zone in the viewport's 2D units (the mouse's and the rig's).
	zone = get_viewport().get_screen_transform().affine_inverse() * zone_pixels
	var zone_size := render_size()
	var path: String = xr.get_display_info().get("path", "")
	print("FEATURES: zone ", zone_pixels, " px (", zone, " in viewport units), render ", zone_size, " (full ", full_render_size, ")")
	# Godot's OpenXR module renders the zone's region of its swapchain; the
	# plugin's own session keeps the window's render size.
	if runtime_window():
		print("FEATURES: SKIPPED the zone's render size check: the runtime has its own window (", DisplayServer.get_name(), ")")
	elif path == "openxr_module" and (zone_size.x >= full_render_size.x or zone_size.y >= full_render_size.y):
		failures.append("render size %s is not smaller than the full %s with a zone" % [zone_size, full_render_size])
	elif path != "openxr_module" and zone_size != full_render_size:
		failures.append("render size %s with a zone, %s without" % [zone_size, full_render_size])
	var rig: DisplayXRRig = get_viewport().get_camera_3d()
	var centre := zone.get_center()
	# 0.6 m: in front of the sample's spinner, which sits behind the middle.
	var point := rig.project_stereo_position(centre, 0.6)
	var back := rig.unproject_stereo_position(point)
	if back.distance_to(centre) > 0.5:
		failures.append("zone project / unproject: %s came back as %s" % [centre, back])
	var body := add_body(point, 0.1)
	body.input_event.connect(func(_camera: Node, event: InputEvent, _position: Vector3, _normal: Vector3, _shape: int) -> void:
		if event is InputEventMouseButton and event.pressed:
			zone_clicks += 1)


func step_zone_click() -> void:
	var rig: DisplayXRRig = get_viewport().get_camera_3d()
	var from := rig.project_stereo_ray_origin(zone.get_center())
	var query := PhysicsRayQueryParameters3D.create(from, from + rig.project_stereo_ray_normal(zone.get_center()) * 100.0)
	var hit := rig.get_world_3d().direct_space_state.intersect_ray(query)
	print("FEATURES: ray at the zone centre hits ", hit.get("collider"), ", picking ", get_viewport().physics_object_picking)
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = zone.get_center()
	click.global_position = zone.get_center()
	# Already in the viewport's 2D units (a real mouse event arrives in window
	# pixels and is converted by the root's canvas transform).
	get_viewport().push_input(click, true)


func step_zone_clear() -> void:
	if zone_clicks != 1:
		failures.append("%d click(s) reached the body in the zone, 1 expected" % zone_clicks)
	xr.clear_display_zone()


func step_cursor_on() -> void:
	if xr.is_display_zone_active():
		failures.append("the display zone is still active after clear_display_zone()")
	if render_size() != full_render_size:
		failures.append("render size %s after the zone, %s before" % [render_size(), full_render_size])
	# A body 0.4 m in front of the rig (converged at 1 m): in front of the glass.
	var rig: DisplayXRRig = get_viewport().get_camera_3d()
	var centre := get_viewport().get_visible_rect().get_center()
	add_body(rig.project_stereo_position(centre, 0.4), 0.3)
	xr.set_cursor_depth_source(DisplayXRInterface.CURSOR_DEPTH_SOURCE_PHYSICS)
	xr.set_cursor_depth_enabled(true)
	cursor_at = centre
	get_viewport().warp_mouse(centre)


# Both tracked eyes at one point (within 1 cm; eyes are 5 cm or more apart):
# nobody is in front of the display, so the views have no disparity and the
# cursor is not lifted.
func eyes_coincide() -> bool:
	var eyes := xr.get_physical_eye_positions()
	return eyes.size() == 2 and eyes[0].distance_to(eyes[1]) < 0.01


func step_cursor_check() -> void:
	var state := xr.get_cursor_depth_state()
	var rays := xr.get_cursor_depth_footprint_rays()
	print("FEATURES: cursor state ", state, ", ", rays.size() / 2, " footprint rays, mouse mode ", Input.mouse_mode, ", shown events ", shown_events)
	if state == DisplayXRInterface.CURSOR_DEPTH_UNSUPPORTED:
		failures.append("the runtime does not support the depth cursor")
		xr.set_cursor_depth_enabled(false)
		return
	if eyes_coincide():
		cursor_skipped = true
		print("FEATURES: SKIPPED the depth cursor checks: the runtime reports both eyes at one point ", xr.get_physical_eye_positions(), " (nobody in front of the display?)")
		xr.set_cursor_depth_enabled(false)
		return
	if runtime_window():
		cursor_skipped = true
		print("FEATURES: SKIPPED the depth cursor checks: the runtime has its own window (", DisplayServer.get_name(), ")")
		xr.set_cursor_depth_enabled(false)
		return
	if DisplayServer.get_name() == "Wayland" and get_viewport().get_mouse_position().distance_to(cursor_at) > 2.0:
		# Godot's Wayland warp needs the pointer over the window, and without
		# the compositor's pointer warp protocol it is not guaranteed.
		cursor_skipped = true
		if pointer_inside:
			print("FEATURES: SKIPPED the depth cursor checks: Godot's mouse warp did not land (the mouse is at ", get_viewport().get_mouse_position(), ", not ", cursor_at, ", with the pointer over the game window)")
		else:
			print("FEATURES: SKIPPED the depth cursor checks: the pointer is not over the game window (the mouse is at ", get_viewport().get_mouse_position(), ", not ", cursor_at, "; under Wayland a game moves it only over its window)")
		xr.set_cursor_depth_enabled(false)
		return
	if state != DisplayXRInterface.CURSOR_DEPTH_LIFTED:
		failures.append("cursor state %d, LIFTED (%d) expected over a body in front of the glass" % [state, DisplayXRInterface.CURSOR_DEPTH_LIFTED])
	if rays.size() != 40:
		failures.append("%d footprint ray values, 40 expected" % rays.size())
	if not "true" in shown_events:
		failures.append("no cursor_depth_shown_changed(true)")
	if Input.mouse_mode != Input.MOUSE_MODE_HIDDEN:
		failures.append("the OS cursor is not hidden while the runtime draws the cursor")
	xr.set_cursor_depth_enabled(false)


func step_cursor_off() -> void:
	if xr.get_cursor_depth_state() != DisplayXRInterface.CURSOR_DEPTH_OFF:
		failures.append("cursor state %d after turning it off" % xr.get_cursor_depth_state())
	if Input.mouse_mode != Input.MOUSE_MODE_VISIBLE:
		failures.append("the OS cursor did not come back")
	if cursor_skipped:
		return
	if shown_events.is_empty() or shown_events[shown_events.size() - 1] != "false":
		failures.append("no cursor_depth_shown_changed(false) at the end")


func _process(_delta: float) -> void:
	if xr == null:
		return
	frame += 1
	if step == 6:
		# Kept at the centre until the check: the cursor reads the OS mouse.
		get_viewport().warp_mouse(cursor_at)
	if frame % wait_frames != 0:
		return
	step += 1
	print("FEATURES: step ", step)
	match step:
		1:
			step_3d()
		2:
			step_local_2d()
		3:
			step_zone()
		4:
			step_zone_click()
		5:
			step_zone_clear()
		6:
			step_cursor_on()
		7:
			step_cursor_check()
		8:
			step_cursor_off()
			for f in failures:
				print("FEATURES: FAIL ", f)
			print("FEATURES: ", "PASS" if failures.is_empty() else "FAIL")
			get_tree().quit(0 if failures.is_empty() else 1)
