extends Node
## Smoke test: runs the sample, switches the display between 2D and 3D a few
## times, and checks that the render target follows the mode. Along the way:
## the eye positions, the eye tracking mode request, an atlas capture, a
## switch to the display rig and back, a quad with the stereo image shader
## (a shader error shows in the log), a DisplayXRWindowUI whose box must be
## in every view of the captured atlases (one in 2D, one in 3D), and stereo
## picking: a click at the centre of the window must reach a body there. Last,
## it stops DisplayXR and starts it again: the views must begin flat, over the
## game's 2D picture, and the 3D must ease in.
##
##   Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
##
## Exit code 0 = pass, 1 = a check failed, 2 = DisplayXR did not start.
## SMOKE_WAIT_FRAMES (environment) sets the frames between switches.

const SWITCHES := 4

var wait_frames := 120

var xr: DisplayXRInterface
var frame := 0
var switches := 0
var mode_events := 0
var failures := PackedStringArray()
var atlas_prefixes := PackedStringArray()
var captured_modes := PackedStringArray()
var pick_point := Vector2()
var ran_when_running := false
var pick_clicks := 0
var click_tick := -1 # physics tick to click after; -1 = no click pending
var first_visible := Vector2()
var first_window := Vector2i()
var restart := RESTART_NONE
var restart_frame := 0
var eyes_apart := 0.0 # before the stop
var eased := false

enum { RESTART_NONE, RESTART_STOPPED, RESTART_STARTED, RESTART_FLAT }

@onready var camera_rig: DisplayXRRig = $Main/XROrigin3D/DisplayXRCamera
@onready var display_rig: DisplayXRRig = $Main/XROrigin3D/DisplayXRDisplay


func _ready() -> void:
	var wait := OS.get_environment("SMOKE_WAIT_FRAMES")
	if wait.is_valid_int() and wait.to_int() > 0:
		wait_frames = wait.to_int()
	xr = DisplayXRInterface.get_singleton()
	if not xr.is_initialized():
		print("SMOKE: DisplayXR did not start")
		get_tree().quit(2)
		return
	xr.display_mode_changed.connect(_on_mode_changed)
	xr.call_when_running(func() -> void: ran_when_running = true)
	xr.display_mode_request_denied.connect(_on_mode_denied)
	add_stereo_quad()
	add_window_ui()


func add_stereo_quad() -> void:
	# Left half red, right half blue.
	var image := Image.create(64, 32, false, Image.FORMAT_RGB8)
	image.fill_rect(Rect2i(0, 0, 32, 32), Color.RED)
	image.fill_rect(Rect2i(32, 0, 32, 32), Color.BLUE)
	var material := ShaderMaterial.new()
	material.shader = load("res://addons/displayxr/shaders/stereo_image.gdshader")
	material.set_shader_parameter("stereo_image", ImageTexture.create_from_image(image))
	var quad := MeshInstance3D.new()
	quad.mesh = QuadMesh.new()
	quad.material_override = material
	quad.position = Vector3(-1.0, 1.5, -0.5)
	add_child(quad)


# The window UI box: top-left of the window, as fractions of its size.
const UI_BOX := Rect2(0.02, 0.04, 0.18, 0.16)


func add_window_ui() -> void:
	var ui := DisplayXRWindowUI.new()
	var box := ColorRect.new()
	box.color = Color.GREEN
	box.anchor_left = UI_BOX.position.x
	box.anchor_top = UI_BOX.position.y
	box.anchor_right = UI_BOX.end.x
	box.anchor_bottom = UI_BOX.end.y
	ui.add_child(box)
	add_child(ui)


func capture(name: String) -> void:
	var result: Dictionary = xr.capture_atlas("user://smoke_" + name, false)
	if result.is_empty():
		failures.append("atlas capture refused")
	else:
		atlas_prefixes.append(result["path_prefix"])


func check_once() -> void:
	if not ran_when_running:
		failures.append("call_when_running did not call")
	# The first located views and the eye tracking mode.
	var info: Dictionary = xr.get_display_info()
	if xr.get_eye_positions().size() != 2 or xr.get_physical_eye_positions().size() != 2:
		failures.append("no eye positions")
	print("SMOKE: viewer at ", xr.get_viewer_position(), ", eye tracking modes ", info.get("eye_tracking_modes"))
	var managed_offered: bool = "managed" in info.get("eye_tracking_modes", PackedStringArray())
	if xr.request_eye_tracking_mode(DisplayXRInterface.EYE_TRACKING_MANAGED) != managed_offered:
		failures.append("managed eye tracking request does not match the modes offered")


func add_pick_target() -> void:
	# A body 0.6 m in front of the rig (before the sample's objects), at the
	# centre of the window. Godot turns its own object picking off in stereo;
	# the rig's picking takes over. Placed in the mode it is clicked in: 2D
	# frames from the display's centre axis, 3D from the viewer.
	var rig: DisplayXRRig = get_viewport().get_camera_3d()
	# Rig screen points are in the viewport's 2D units. While XR renders the
	# window, the root canvas transform maps the mouse (window pixels) to them.
	pick_point = get_viewport().get_visible_rect().size * 0.5
	var point := rig.project_stereo_position(pick_point, 0.6)
	var back := rig.unproject_stereo_position(point)
	if back.distance_to(pick_point) > 0.5:
		failures.append("stereo project / unproject: %s came back as %s" % [pick_point, back])
	var body := StaticBody3D.new()
	var shape := CollisionShape3D.new()
	var box := BoxShape3D.new()
	box.size = Vector3(0.1, 0.1, 0.1)
	shape.shape = box
	body.add_child(shape)
	body.input_event.connect(func(_camera: Node, event: InputEvent, _position: Vector3, _normal: Vector3, _shape: int) -> void:
		if event is InputEventMouseButton and event.pressed:
			pick_clicks += 1)
	add_child(body)
	body.global_position = point


func print_pick_state() -> void:
	var vp := get_viewport()
	var rig: DisplayXRRig = vp.get_camera_3d()
	var names := PackedStringArray()
	for child in vp.get_children(true):
		names.append(child.name)
	var from := rig.project_stereo_ray_origin(pick_point)
	var to := from + rig.project_stereo_ray_normal(pick_point) * rig.far
	var hit := rig.get_world_3d().direct_space_state.intersect_ray(PhysicsRayQueryParameters3D.create(from, to))
	print("SMOKE: picking state: viewport picking ", vp.physics_object_picking, ", taken ", vp.has_meta("_displayxr_object_picking"),
			", rig ", rig.name, " xr ", rig.is_xr_active(), ", children ", names, ", ray ", from, " -> ", hit.get("position", "no hit"))


func click_pick_target() -> void:
	# After a physics tick, which put the body into the physics space (two
	# frames can be less than one tick), and before the switch back to 3D moves
	# the views. Sent in window pixels, as the mouse does, at the window's
	# centre.
	var at := Vector2(get_window().size) * 0.5
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = at
	click.global_position = at
	get_viewport().push_input(click)


func check_atlases_written() -> void:
	for prefix in atlas_prefixes:
		var dir := prefix.get_base_dir()
		var stem := prefix.get_file()
		var found := false
		for file in DirAccess.get_files_at(dir):
			if not (file.begins_with(stem + "_atlas_") and file.ends_with(".png")):
				continue
			found = true
			print("SMOKE: atlas written: ", file)
			var path := dir.path_join(file)
			# The runtime also writes the woven output (.woven.png): not tiled.
			if file.ends_with(".woven.png") or check_window_ui_in(path):
				DirAccess.remove_absolute(path) # kept when it failed, to look at
		if not found:
			failures.append("no atlas PNG for " + prefix)


func check_window_ui_in(path: String) -> bool:
	# "<prefix>_atlas_<views>_<cols>x<rows>.png": the UI box must be in every tile.
	var tiles := path.get_basename().get_slice("_atlas_", 1).get_slice("_", 1).split("x")
	var image := Image.load_from_file(path)
	if image == null or tiles.size() != 2:
		failures.append("cannot read " + path)
		return false
	var cols := tiles[0].to_int()
	var rows := tiles[1].to_int()
	var tile := Vector2(image.get_width() / cols, image.get_height() / rows)
	for row in rows:
		for col in cols:
			var p := Vector2(col, row) * tile + UI_BOX.get_center() * tile
			var c := image.get_pixelv(Vector2i(p))
			if not (c.g > 0.6 and c.r < 0.35 and c.b < 0.35):
				failures.append("window UI not in tile %d,%d of %s (%s)" % [col, row, path.get_file(), c])
				return false
	return true


func eye_separation() -> float:
	var eyes := xr.get_eye_positions()
	return eyes[0].distance_to(eyes[1]) if eyes.size() == 2 else -1.0


func begin_restart() -> void:
	eyes_apart = eye_separation()
	print("SMOKE: stopping DisplayXR (eyes %.4f apart)" % eyes_apart)
	if eyes_apart <= 0.0:
		failures.append("the eyes are not apart in 3D")
	xr.uninitialize()
	if xr.is_initialized():
		failures.append("DisplayXR runs after uninitialize()")
	restart = RESTART_STOPPED
	restart_frame = frame


func step_restart() -> void:
	var separation := eye_separation() if xr.is_initialized() else -1.0
	match restart:
		RESTART_STOPPED:
			if frame - restart_frame < 60:
				return
			print("SMOKE: starting it again")
			if not camera_rig.start():
				failures.append("DisplayXR did not start again")
				finish()
				return
			restart = RESTART_STARTED
			restart_frame = frame
		RESTART_STARTED:
			if separation >= 0.0:
				if separation > eyes_apart * 0.01:
					failures.append("the views begin %.4f apart after the start, not flat" % separation)
				restart = RESTART_FLAT
		RESTART_FLAT:
			eased = eased or xr.is_mode_switching()
			if xr.is_display_3d() and not xr.is_mode_switching() and separation > eyes_apart * 0.5:
				if xr.mode_switch_seconds > 0.0 and not eased:
					failures.append("the 3D did not ease in after the start")
				print("SMOKE: 3D again, eyes %.4f apart" % separation)
				finish()
				return
	if restart != RESTART_STOPPED and frame - restart_frame > 1200:
		failures.append("no 3D again after the start (eyes %.4f apart)" % separation)
		finish()


func finish() -> void:
	for f in failures:
		print("SMOKE: FAIL ", f)
	print("SMOKE: ", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 1)
	set_process(false)


func _process(_delta: float) -> void:
	if xr == null:
		return
	frame += 1
	if restart != RESTART_NONE:
		step_restart()
		return
	if frame % wait_frames == wait_frames / 2:
		# Midway between switches, so the mode holds until the runtime
		# captures (at the next frame): once in 2D, once in 3D.
		var mode := "3d" if xr.is_display_3d() else "2d"
		if xr.get_display_info().get("can_capture_atlas", false) and not mode in captured_modes:
			captured_modes.append(mode)
			capture(mode)
	if click_tick >= 0 and Engine.get_physics_frames() > click_tick:
		click_tick = -1
		click_pick_target()
	if frame % wait_frames != 0:
		return

	var info: Dictionary = xr.get_display_info()
	var is_3d: bool = xr.is_display_3d()
	var views: int = info.get("view_count", 0)
	var path: String = info.get("path", "")
	print("SMOKE: frame ", frame, " (", path, "): ", "3D" if is_3d else "2D", ", render ", info.get("render_size"), ", ", views, " view(s), in the ", info.get("window", "?"), " window")
	# On Godot's OpenXR module Godot always renders both views; the runtime
	# shows view 0 in 2D. The plugin's own D3D12 path renders one view in 2D.
	var expected_views := 2 if (is_3d or path == "openxr_module") else 1
	if views != expected_views:
		failures.append("frame %d: %s mode with %d view(s)" % [frame, "3D" if is_3d else "2D", views])
	# The main viewport's 2D units stay the same in 2D and 3D (the swapchain's
	# on the OpenXR module, the window's with keep_2d_size on the own session).
	var visible := get_viewport().get_visible_rect().size
	# Again from here when the window's size changes: the plugin moves the
	# window to the 3D display whenever the display's rect arrives.
	if first_visible == Vector2() or get_window().size != first_window:
		first_visible = visible
		first_window = get_window().size
	elif visible != first_visible and ProjectSettings.get_setting("displayxr/rendering/keep_2d_size", true):
		failures.append("frame %d: the main viewport is %s in %s mode, %s before" % [frame, visible, "3D" if is_3d else "2D", first_visible])
	# The plugin sets the main viewport's 3D settings in the rendering server
	# only: its own properties keep the sample's (scale 1, bias 0).
	if get_viewport().scaling_3d_scale != 1.0 or get_viewport().texture_mipmap_bias != 0.0:
		failures.append("frame %d: the main viewport's own 3D scale %f / mipmap bias %f changed" % [frame, get_viewport().scaling_3d_scale, get_viewport().texture_mipmap_bias])
	# With keep_2d_size the own session renders 3D modes' scene at the view
	# size, and takes Godot's log2(scale) finer mips for it back out.
	if path == "d3d12_direct" and ProjectSettings.get_setting("displayxr/rendering/keep_2d_size", true):
		var render_3d: Dictionary = info.get("render_3d", {})
		var scale_3d: float = render_3d.get("scaling_3d_scale", 1.0)
		var bias: float = render_3d.get("texture_mipmap_bias", 0.0)
		var expected_bias := -log(scale_3d) / log(2.0) if scale_3d < 1.0 else 0.0
		if is_3d and scale_3d >= 1.0:
			failures.append("frame %d: 3D renders the scene at 3D scale %f" % [frame, scale_3d])
		if not is_3d and not render_3d.is_empty():
			failures.append("frame %d: 2D renders with %s" % [frame, render_3d])
		if absf(bias - expected_bias) > 0.001:
			failures.append("frame %d: texture mipmap bias %f at 3D scale %f, %f expected" % [frame, bias, scale_3d, expected_bias])

	if switches == 0:
		check_once()
	elif switches == 1:
		add_pick_target()
		click_tick = Engine.get_physics_frames()
	elif switches == 2:
		if pick_clicks != 1:
			failures.append("%d click(s) reached the picking target, 1 expected" % pick_clicks)
			print_pick_state()
		print("SMOKE: switching to the display rig")
		display_rig.make_current()
	elif switches == 3:
		if xr.get_eye_positions().size() != 2:
			failures.append("no views on the display rig")
		print("SMOKE: back to the camera rig")
		camera_rig.make_current()

	if switches >= SWITCHES:
		check_atlases_written()
		if mode_events < SWITCHES:
			failures.append("%d mode change event(s) for %d request(s)" % [mode_events, SWITCHES])
		begin_restart()
		return

	switches += 1
	print("SMOKE: requesting ", "2D" if is_3d else "3D")
	xr.request_display_mode(not is_3d)
	# The smooth switch: 3D -> 2D ramps the disparity out before the mode
	# request goes out.
	if is_3d and xr.mode_switch_seconds > 0.0 and not (xr.is_mode_switching() and xr.is_display_3d()):
		failures.append("frame %d: 3D -> 2D did not start with a disparity ramp" % frame)


func _on_mode_changed(is_3d: bool) -> void:
	mode_events += 1
	print("SMOKE: display is now ", "3D" if is_3d else "2D")


func _on_mode_denied(requested_3d: bool, reason: DisplayXRInterface.ModeRequestDenial) -> void:
	# The window is hidden (covered by another window): the runtime keeps
	# the request and applies it when the window is seen again.
	if reason == DisplayXRInterface.DENIED_WINDOW_HIDDEN:
		print("SMOKE: request deferred, the window is hidden")
		return
	failures.append("request for %s denied (reason %d)" % ["3D" if requested_3d else "2D", reason])
