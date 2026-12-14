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
##   Esc        quit
##   Mouse      hover highlights an object, a click prints its name (stereo
##              object picking: the ray goes through the views the display shows)

@onready var camera_rig: DisplayXRCamera = $XROrigin3D/DisplayXRCamera
@onready var display_rig: DisplayXRDisplay = $XROrigin3D/DisplayXRDisplay
@onready var spinner: Node3D = $Spinner

## The script API, also while DisplayXR is not running.
var xr := DisplayXRInterface.get_singleton()
var manual_eye_tracking := false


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


func _on_display_mode_changed(is_3d: bool) -> void:
	print("DisplayXR sample: display is now ", "3D" if is_3d else "2D")


func _on_display_mode_request_denied(requested_3d: bool, reason: DisplayXRInterface.ModeRequestDenial) -> void:
	print("DisplayXR sample: ", "3D" if requested_3d else "2D", " request denied (reason ", reason, ")")


func _on_eye_tracking_changed(is_tracking: bool, _mode: DisplayXRInterface.EyeTrackingMode) -> void:
	print("DisplayXR sample: eye tracking ", "on" if is_tracking else "off")
