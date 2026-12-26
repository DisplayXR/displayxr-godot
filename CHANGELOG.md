# Changelog

## Unreleased

- Linux: the game no longer crashes while Godot's OpenXR module loads the
  runtime. The plugin exported the libstdc++ it carries, and glibc then shared
  its locale ids with the system's libstdc++, which arrives with the runtime:
  a runtime library that wrote a number to a C++ stream called into the wrong
  object. The Linux library now exports its entry points only, and CI checks
  it. (With 0.1.0, start the game with `LD_PRELOAD=libstdc++.so.6`.)
- Linux, Wayland: the 3D image goes into a sub-surface of the game window
  (`XR_DXR_wayland_surface_binding` spec 2), so the runtime no longer opens a
  second window. The plugin finds the window through a Vulkan layer it sets
  for Godot's Vulkan instance once the OpenXR instance is made
  (`VK_ADD_LAYER_PATH`, or `VK_LAYER_PATH` with the loader's own folders on a
  loader older than 1.3.207 or in front of a `VK_LAYER_PATH` already set),
  and only for a game that runs on Wayland outside
  the editor's Game tab. The size and refresh follow the game window. With
  `move_to_display` on, the runtime's GNOME Shell extension moves the window
  to the 3D display (a Wayland window cannot move itself; without the
  extension, move it by hand), and with `fullscreen_on_display` on it goes
  fullscreen there. While the session runs,
  Godot's V-Sync is mailbox: the runtime's surface covers Godot's, which then
  gets no frame callbacks. `DXR_GODOT_NO_WAYLAND_WEAVE=1` turns it off.
- Starting DisplayXR again while the game runs no longer shows its first
  frame with a wider view than the camera's.
- README: Linux offers Vulkan only (no OpenGL binding in the runtime); on
  Android, where the runtime opens its own view, the display zone and the
  depth cursor follow the game window's pixels.
- `get_display_info()` has a `window` key: `"game"` when the runtime
  presents into the game window, `"runtime"` when it shows the 3D image in a
  window of its own (also before DisplayXR has a session).
- The features test skips the zone's render size check and the depth cursor
  checks when the runtime has its own window (`window` is `"runtime"`), and
  the depth cursor checks under Wayland when the mouse could not be moved to
  the body (the pointer is not over the game window, or Godot's warp did not
  land); it says which. With the 3D image in the game window, a 0 x 0 render
  size fails.

## [0.1.0] - 2026-12-18

First version.

- GDExtension for Godot 4.8 or later on Windows, Direct3D 12 (Forward+ and Mobile).
- Loads the DisplayXR runtime directly and presents through a child window bound
  with `XR_DXR_win32_window_binding`.
- Godot renders both eye views straight into the runtime's swapchain (no copy).
- `DisplayXRCamera` (camera rig) and `DisplayXRDisplay` (display rig) nodes,
  using `XR_DXR_view_rig`. Several rigs per scene; `make_current()` switches.
- `DisplayXRCamera.scale_depth_with_convergence`, on by default as in the
  Unity and Unreal plugins: head motion is scaled by the convergence distance
  over the display's nominal viewing distance, so depth and head-motion
  parallax keep their physical viewing angles at any convergence distance.
- 2D/3D switching from script, display info, mode change and denial signals.
- Falls back to 2D when DisplayXR cannot start or the session is lost.
- Sample scene, with a 2D and a 3D app icon, and a 2D/3D switch smoke test.
- Runs on Godot's own OpenXR module when *XR > OpenXR > Enabled* is on: an
  OpenXR extension wrapper adds the child window, the view rig, the display
  info and mode switching to Godot's session. This covers Vulkan, Direct3D 12
  and OpenGL (Compatibility). Linux and Android builds.
- Eye tracking from script: eye and viewer positions (rig space and display
  space), managed or manual mode, and the `eye_tracking_changed` signal.
- Atlas capture to PNG (`capture_atlas()`, `XR_DXR_atlas_capture`).
- Stereo shader include (`displayxr_stereo.gdshaderinc`) and a stereo image
  shader for side-by-side and top-bottom images.
- Windows exports write the DisplayXR app manifest (`<exe>.displayxr.json`)
  and its icons, from the *DisplayXR > App Manifest* project settings.
- Editor gizmos for the convergence plane and the virtual display, and
  configuration warnings on the rig nodes.
- Stereo object picking: while a rig node renders DisplayXR's views it takes
  over the viewport's physics object picking, with the ray through the views
  the display shows. `project_stereo_ray_origin` / `_normal`,
  `project_stereo_position`, `unproject_stereo_position`,
  `is_stereo_position_behind` and `get_eye_transform` on the rig nodes.
- `DisplayXRWindowUI`: a `CanvasLayer` drawn over the 3D views as a
  window-space layer, at a set disparity.
- `DisplayXRAutoConvergence`: a port of the Unity plugin's auto-convergence
  (Auto, Raycast and Target modes).
- 2D/3D switches ease the stereo out and in (`mode_switch_seconds`, setting
  `displayxr/rendering/mode_switch_seconds`), in the Unity plugin's order.
- Atlas captures go to `<Pictures>/DisplayXR/<project>-<n>` by default and
  send `atlas_saved` / `atlas_capture_failed`; `projection_only` defaults to
  on.
- `DisplayXRInterface.get_singleton()`, `call_when_running()`,
  `session_started`, and the tracking mode in `eye_tracking_changed`.
- Own session: on a machine with several GPUs the runtime is pointed at
  Godot's GPU (`DXR_D3D_FORCE_GPU`, unless set; it overrides the Dashboard's
  Target GPU); if it still picks another one, 3D does not start. A session
  that stays stopped falls back to 2D after 3 seconds; a loss reported by a
  frame call ends the session like a loss event. After either, the rig that
  was current starts DisplayXR again when the window gets the focus back
  (`restart_on_focus`, on by default), or when its `start()` is called. Godot's separate render thread mode (also `--render-thread`) is
  refused. The window is moved again when the display's position arrives
  late, and found on the right monitor on mixed-DPI desktops.
- Hands and controllers on the plugin's own session: `XR_EXT_hand_tracking`
  joints in the rig frame, `khr/simple_controller` and the Logitech MX Ink
  stylus, published as Godot's `left_hand` / `right_hand` and
  `/user/hand_tracker/left` / `right` trackers, with haptics. Project settings
  `displayxr/input/hand_tracking` and `displayxr/input/controllers`.
- Editor: a **DisplayXR** menu in the 3D editor's toolbar and Scene dock
  right-click items that add a camera-centric or display-centric rig
  (`XROrigin3D` with the rig node, one undo step); node icons for the rig
  nodes and `DisplayXRWindowUI`; **Project > Tools > DisplayXR Project Check**,
  rules ported from the Unity plugin's project validation with one-click,
  undoable setting fixes (an export logs the failing errors).
- *DisplayXR > App Manifest > Register On Export* (off by default): a Windows
  export also writes `%LOCALAPPDATA%\DisplayXR\apps\<Name>.displayxr.json`
  with `exe_path` and its icons, as the Unity plugin's *Register with
  DisplayXR*. A file there that points at another existing executable is
  left alone.
- Depth-aware cursor (`XR_DXR_cursor_depth`): the runtime draws the mouse
  cursor in stereo just in front of the content under it (Auto, Measured or
  Physics source, or a hit point from script), and the OS cursor is hidden
  while it does. Project settings `displayxr/cursor_depth/*`.
- Display zone (`XR_DXR_display_zones`): `set_display_zone()` puts the 3D
  views in one rect of the window (window pixels), with an optional soft edge
  (`XR_DXR_display_zones` spec 3). On Godot's OpenXR module the zone is
  chained on the projection layer Godot submits.
- `DisplayXRLocal2D`: a `CanvasLayer` shown flat in a rect of the window
  (fractions of the window) as an `XR_DXR_local_3d_zone` Local2D layer (spec 4
  or later); with an older runtime it is drawn as a window-space layer.
- While XR renders the window, the root's canvas transform maps the mouse to
  the main viewport's 2D units (the render target's), so `DisplayXRWindowUI`
  Controls take clicks in 3D and the rig's screen points match the mouse.
- Own session: the main viewport keeps the window's size in every display
  mode (`displayxr/rendering/keep_2d_size`, on by default), so Controls keep
  their size across 2D/3D switches. 3D modes render the 3D scene at the view
  size through the root's 3D resolution scale, with nearest scaling for a
  whole factor so the views get the rendered pixels unchanged, and the
  texture mipmap bias Godot adds for that scale taken back out. There
  `get_display_info().render_size` is the render target (the window's size),
  no longer the view size: the 3D scene renders at `render_size` times
  `render_3d.scaling_3d_scale`. The window-size target costs video memory
  (about 760 MiB more on an 8K display), not frame time; turn the setting off
  on a GPU with little memory.
- While DisplayXR renders the main viewport, in 2D and 3D, the root's FSR 1
  or MetalFX spatial scaling renders as bilinear and its SMAA as FXAA: Godot
  4.8 writes their output to the render target's own texture, not to the XR
  image, so the views came out black or cropped, and FSR 1 takes no texture
  array (the XR image in 2D too).
- The plugin sets the root's 3D scale, scaling mode, mipmap bias and
  screen-space AA in the rendering server only; the root's properties keep
  the game's values, which render again when DisplayXR stops.
  `get_display_info().render_3d` reports the values Godot renders with
  while they differ from the game's.
- Plain 2D UI that Godot does not draw into the stereo views (a `CanvasLayer`
  that is not a `DisplayXRWindowUI`, `Control`s and `Node2D`s on the root
  canvas): a
  project check rule for the main scene, and a log warning listing the
  visible ones at the first stereo frame. A `SubViewportContainer` that
  shows a rig's `SubViewport` is not counted.
- Version 0.1.0 (`VERSION`, `DisplayXRInterface.get_plugin_version()`, in the
  start-up log line). CI runs on every pull request; a `v*` tag builds every
  platform and drafts a GitHub Release with the addon zip, and the
  `/release` skill signs the Windows libraries and publishes it.
- Linux under X11 (Godot's OpenXR module): the runtime presents into a child
  of the game window with `XR_DXR_xlib_window_binding`, so the 3D image shows
  in the game window and input goes to Godot; libX11 is loaded at run time.
  The game window moves to the 3D display as on Windows. Under Wayland the
  runtime still opens its own window.
- macOS (Godot's OpenXR module, Metal or Vulkan): the runtime presents into
  a view over Godot's content view with `XR_DXR_cocoa_window_binding`; input
  goes to Godot. Window UI layers are built for Metal too. The game window
  moves to the 3D display as on Windows. In the editor's Game tab the game
  has no window of its own (`--embedded`), so the runtime shows it in a
  separate window. The library is a universal `.framework` for macOS 11 or
  later, built in CI; it is neither signed nor notarized (the README and the
  release notes say how to clear the quarantine flag). Like Linux and
  Android, macOS is not tried on a 3D display yet.
- Android exports with *XR Mode* OpenXR get the Khronos OpenXR loader and the
  manifest queries that let the game reach the DisplayXR runtime, run on the
  runtime's service (`com.displayxr.force_ipc`), and get the DisplayXR client
  library when it is in `addons/displayxr/android/`. The
  project check covers the Android preset's XR mode, Gradle build and Min SDK.
