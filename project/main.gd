extends Node3D
## DisplayXR sample: a few objects at different depths, seen through a
## camera-centric rig (DisplayXRCamera) or a display-centric one
## (DisplayXRDisplay, a virtual window at the green ring).
##
## Keys:
##   V          switch the display between 2D and 3D
##   R          switch between the camera rig and the display rig
##   T          switch eye tracking between managed and manual
##   WASD / QE  move the rig
##   Up / Down  convergence distance (camera rig)
##   F1         print the display info and the viewer position
##   F2         capture the runtime's atlas to a PNG
##   U          a 2D panel with a button over the 3D views (DisplayXRWindowUI)
##   C          the depth-aware cursor on / off
##   Z          a display zone on / off: 3D only in the middle of the window
##   L          a flat 2D note in a corner (DisplayXRLocal2D) on / off
##   H          print the hand and controller trackers
##   Esc        quit
##   Mouse      hover highlights an object, a click prints its name (stereo
##              object picking: the ray goes through the views the display shows)

@onready var camera_rig: DisplayXRCamera = $XROrigin3D/DisplayXRCamera
@onready var display_rig: DisplayXRDisplay = $XROrigin3D/DisplayXRDisplay
@onready var spinner: Node3D = $Spinner

## The script API, also while DisplayXR is not running.
var xr := DisplayXRInterface.get_singleton()
var manual_eye_tracking := false
var panel: DisplayXRWindowUI
var panel_clicks := 0
var note: DisplayXRLocal2D


func _ready() -> void:
	xr.display_mode_changed.connect(_on_display_mode_changed)
	xr.display_mode_request_denied.connect(_on_display_mode_request_denied)
	xr.eye_tracking_changed.connect(_on_eye_tracking_changed)
	xr.session_lost.connect(func(): print("DisplayXR sample: session lost, now 2D"))
	if xr.is_initialized():
		print("DisplayXR sample: 3D is running")
	else:
		print("DisplayXR sample: DisplayXR did not start, rendering in 2D")
	for path in ["Spinner", "NearBox", "NearSphere", "FarBox"]:
		make_pickable(get_node(path))
	make_panel()
	make_note()


func make_pickable(mesh: MeshInstance3D) -> void:
	# A collision body for the mouse: the rig's stereo picking sends it
	# mouse_entered / mouse_exited and input_event, as Godot's own picking does.
	mesh.create_convex_collision()
	var body: StaticBody3D = mesh.get_child(mesh.get_child_count() - 1)
	var highlight := StandardMaterial3D.new()
	highlight.albedo_color = Color(1, 1, 1, 0.35)
	highlight.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	highlight.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	body.mouse_entered.connect(func() -> void: mesh.material_overlay = highlight)
	body.mouse_exited.connect(func() -> void: mesh.material_overlay = null)
	body.input_event.connect(func(_camera: Node, event: InputEvent, _position: Vector3, _normal: Vector3, _shape: int) -> void:
		if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
			print("DisplayXR sample: clicked ", mesh.name))


func make_panel() -> void:
	# A plain CanvasLayer is not shown while 3D runs; the runtime draws a
	# DisplayXRWindowUI over the views, and its Controls take clicks as usual.
	# Anchored, so it keeps its place in every display mode.
	panel = DisplayXRWindowUI.new()
	panel.visible = false
	var frame := PanelContainer.new()
	frame.anchor_left = 0.03
	frame.anchor_top = 0.04
	var column := VBoxContainer.new()
	var title := Label.new()
	title.text = "DisplayXRWindowUI"
	var button := Button.new()
	button.text = "Click me"
	button.pressed.connect(func() -> void:
		panel_clicks += 1
		button.text = "Clicked %d" % panel_clicks
		print("DisplayXR sample: panel button clicked (", panel_clicks, ")"))
	column.add_child(title)
	column.add_child(button)
	frame.add_child(column)
	panel.add_child(frame)
	add_child(panel)


func make_note() -> void:
	# Shown flat over the 3D window in a rect given in fractions of the window;
	# the panel inside is anchored at the same fractions, so it fills it.
	note = DisplayXRLocal2D.new()
	note.rect = Rect2(0.68, 0.74, 0.28, 0.2)
	note.visible = false
	# An opaque backdrop and large text: a display whose lens switches only as
	# a whole stays 3D under the note, and thin strokes break up there.
	var frame := PanelContainer.new()
	frame.anchor_left = note.rect.position.x
	frame.anchor_top = note.rect.position.y
	frame.anchor_right = note.rect.end.x
	frame.anchor_bottom = note.rect.end.y
	var backdrop := StyleBoxFlat.new()
	backdrop.bg_color = Color(0.08, 0.08, 0.1)
	backdrop.set_content_margin_all(12)
	frame.add_theme_stylebox_override("panel", backdrop)
	var text := Label.new()
	text.text = "DisplayXRLocal2D: flat 2D over the 3D window, composited after the weave."
	text.add_theme_font_size_override("font_size", 28)
	text.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	frame.add_child(text)
	note.add_child(frame)
	add_child(note)


func toggle_zone() -> void:
	if xr.get_display_zone().has_area():
		xr.clear_display_zone()
		print("DisplayXR sample: display zone off")
		return
	# In the window's pixels: the middle half, with a soft edge.
	var window := Vector2(get_window().size)
	xr.set_display_zone(Rect2(window * 0.25, window * 0.5), 16.0)
	print("DisplayXR sample: display zone on")
	get_tree().create_timer(0.5).timeout.connect(func() -> void:
		if not xr.is_display_zone_active():
			print("DisplayXR sample: the runtime did not take the display zone"))


func print_trackers() -> void:
	for tracker_name in ["left_hand", "right_hand", "/user/hand_tracker/left", "/user/hand_tracker/right"]:
		var tracker := XRServer.get_tracker(tracker_name)
		if tracker is XRHandTracker:
			var hand := tracker as XRHandTracker
			var palm := hand.get_hand_joint_transform(XRHandTracker.HAND_JOINT_PALM).origin
			print("DisplayXR sample: ", tracker_name, " tracking ", hand.has_tracking_data, ", palm ", palm)
		elif tracker is XRPositionalTracker:
			var pose := (tracker as XRPositionalTracker).get_pose(&"aim")
			var where: String = str(pose.transform.origin) if pose and pose.has_tracking_data else "no pose"
			print("DisplayXR sample: ", tracker_name, " ", (tracker as XRPositionalTracker).profile, ", aim ", where)
		else:
			print("DisplayXR sample: ", tracker_name, " not published")


func _process(delta: float) -> void:
	spinner.rotate_y(delta * 0.8)
	spinner.rotate_x(delta * 0.3)

	var move := Vector3.ZERO
	if Input.is_key_pressed(KEY_A): move.x -= 1.0
	if Input.is_key_pressed(KEY_D): move.x += 1.0
	if Input.is_key_pressed(KEY_W): move.z -= 1.0
	if Input.is_key_pressed(KEY_S): move.z += 1.0
	if Input.is_key_pressed(KEY_Q): move.y -= 1.0
	if Input.is_key_pressed(KEY_E): move.y += 1.0
	current_rig().position += move * delta * 1.5


func current_rig() -> DisplayXRRig:
	return camera_rig if camera_rig.is_current() else display_rig


func _unhandled_input(event: InputEvent) -> void:
	if not (event is InputEventKey and event.pressed and not event.echo):
		return
	match event.keycode:
		KEY_ESCAPE:
			get_tree().quit()
		KEY_V:
			if xr.is_initialized():
				var want_3d: bool = not xr.is_display_3d()
				print("DisplayXR sample: requesting ", "3D" if want_3d else "2D")
				xr.request_display_mode(want_3d)
		KEY_R:
			# The current camera's rig drives the views.
			var next: DisplayXRRig = display_rig if camera_rig.is_current() else camera_rig
			next.make_current()
			print("DisplayXR sample: now on the ", "display" if next == display_rig else "camera", " rig")
		KEY_T:
			if xr.is_initialized():
				manual_eye_tracking = not manual_eye_tracking
				var mode := DisplayXRInterface.EYE_TRACKING_MANUAL if manual_eye_tracking else DisplayXRInterface.EYE_TRACKING_MANAGED
				var ok: bool = xr.request_eye_tracking_mode(mode)
				print("DisplayXR sample: eye tracking ", "manual" if manual_eye_tracking else "managed", "" if ok else " (not supported)")
		KEY_UP:
			camera_rig.convergence_distance += 0.25
			print("DisplayXR sample: convergence distance ", camera_rig.convergence_distance)
		KEY_DOWN:
			camera_rig.convergence_distance = max(0.25, camera_rig.convergence_distance - 0.25)
			print("DisplayXR sample: convergence distance ", camera_rig.convergence_distance)
		KEY_F1:
			if xr:
				print(JSON.stringify(xr.get_display_info(), "  "))
				print("DisplayXR sample: viewer at ", current_rig().to_global(xr.get_viewer_position()),
						" (", xr.get_physical_eye_positions(), " m from the display centre)")
		KEY_F2:
			if xr.is_initialized():
				var capture: Dictionary = xr.capture_atlas()
				print("DisplayXR sample: atlas capture ", capture if not capture.is_empty() else "not available")
		KEY_U:
			panel.visible = not panel.visible
		KEY_C:
			xr.set_cursor_depth_enabled(not xr.is_cursor_depth_enabled())
			print("DisplayXR sample: depth cursor ", "on" if xr.is_cursor_depth_enabled() else "off")
		KEY_Z:
			toggle_zone()
		KEY_L:
			note.visible = not note.visible
			if note.visible:
				get_tree().create_timer(0.5).timeout.connect(func() -> void:
					if note.get_pixel_rect().has_area():
						print("DisplayXR sample: the note is a Local2D layer at ", note.get_pixel_rect())
					elif note.is_layered():
						print("DisplayXR sample: the note is a window layer (this runtime has no Local2D layers)")
					else:
						print("DisplayXR sample: the note is not layered (2D)"))
		KEY_H:
			print_trackers()


func _on_display_mode_changed(is_3d: bool) -> void:
	print("DisplayXR sample: display is now ", "3D" if is_3d else "2D")


func _on_display_mode_request_denied(requested_3d: bool, reason: DisplayXRInterface.ModeRequestDenial) -> void:
	print("DisplayXR sample: ", "3D" if requested_3d else "2D", " request denied (reason ", reason, ")")


func _on_eye_tracking_changed(is_tracking: bool, _mode: DisplayXRInterface.EyeTrackingMode) -> void:
	print("DisplayXR sample: eye tracking ", "on" if is_tracking else "off")
