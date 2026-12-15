extends Node3D
## DisplayXR sample: a few objects at different depths in front of a
## DisplayXRCamera.
##
## Keys:
##   V          switch the display between 2D and 3D
##   WASD / QE  move the camera
##   Up / Down  convergence distance
##   F1         print the display info
##   Esc        quit

@onready var camera: DisplayXRCamera = $XROrigin3D/DisplayXRCamera
@onready var spinner: Node3D = $Spinner

var xr: XRInterface


func _ready() -> void:
	xr = XRServer.find_interface("DisplayXR")
	if xr and xr.is_initialized():
		print("DisplayXR sample: 3D is running")
		xr.display_mode_changed.connect(_on_display_mode_changed)
		xr.display_mode_request_denied.connect(_on_display_mode_request_denied)
		xr.session_lost.connect(func(): print("DisplayXR sample: session lost, now 2D"))
	else:
		print("DisplayXR sample: DisplayXR did not start, rendering in 2D")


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
	camera.position += move * delta * 1.5


func _unhandled_input(event: InputEvent) -> void:
	if not (event is InputEventKey and event.pressed and not event.echo):
		return
	match event.keycode:
		KEY_ESCAPE:
			get_tree().quit()
		KEY_V:
			if xr and xr.is_initialized():
				var want_3d: bool = not xr.is_display_3d()
				print("DisplayXR sample: requesting ", "3D" if want_3d else "2D")
				xr.request_display_mode(want_3d)
		KEY_UP:
			camera.convergence_distance += 0.25
			print("DisplayXR sample: convergence distance ", camera.convergence_distance)
		KEY_DOWN:
			camera.convergence_distance = max(0.25, camera.convergence_distance - 0.25)
			print("DisplayXR sample: convergence distance ", camera.convergence_distance)
		KEY_F1:
			if xr:
				print(JSON.stringify(xr.get_display_info(), "  "))


func _on_display_mode_changed(is_3d: bool) -> void:
	print("DisplayXR sample: display is now ", "3D" if is_3d else "2D")


func _on_display_mode_request_denied(requested_3d: int, reason: int) -> void:
	print("DisplayXR sample: mode request denied (reason ", reason, ")")
