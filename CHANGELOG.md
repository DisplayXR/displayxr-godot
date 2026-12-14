# Changelog

## Unreleased

First version.

- GDExtension for Godot 4.8 or later on Windows, Direct3D 12 (Forward+ and Mobile).
- Loads the DisplayXR runtime directly and presents through a child window bound
  with `XR_DXR_win32_window_binding`.
- Godot renders both eye views straight into the runtime's swapchain (no copy).
- `DisplayXRCamera` (camera rig) and `DisplayXRDisplay` (display rig) nodes,
  using `XR_DXR_view_rig`.
- 2D/3D switching from script, display info, mode change and denial signals.
- Falls back to 2D when DisplayXR cannot start or the session is lost.
- Sample scene and a 2D/3D switch smoke test.
