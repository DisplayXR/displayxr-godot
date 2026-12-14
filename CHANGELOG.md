# Changelog

## Unreleased

First version.

- GDExtension for Godot 4.8 or later on Windows, Direct3D 12 (Forward+ and Mobile).
- Loads the DisplayXR runtime directly and presents through a child window bound
  with `XR_DXR_win32_window_binding`.
- Godot renders both eye views straight into the runtime's swapchain (no copy).
- `DisplayXRCamera` (camera rig) and `DisplayXRDisplay` (display rig) nodes,
  using `XR_DXR_view_rig`. Several rigs per scene; `make_current()` switches.
- 2D/3D switching from script, display info, mode change and denial signals.
- Falls back to 2D when DisplayXR cannot start or the session is lost.
- Sample scene and a 2D/3D switch smoke test.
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
