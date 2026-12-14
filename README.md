# DisplayXR — Godot Plugin

Godot plugin for rendering on eye-tracked 3D light field displays through the
DisplayXR OpenXR runtime. It is a GDExtension that adds an XR interface and two
camera nodes, in the same shape as the DisplayXR Unity and Unreal plugins.

**Status:** first version. Windows, Direct3D 12, Godot 4.8 or later.

## Contents

- [Overview](#overview)
- [Requirements](#requirements)
- [Building](#building)
- [Adding the plugin to a project](#adding-the-plugin-to-a-project)
- [Scene setup](#scene-setup)
- [Script API](#script-api)
- [Project settings](#project-settings)
- [Stereo shaders](#stereo-shaders)
- [Exporting for the DisplayXR shell](#exporting-for-the-displayxr-shell)
- [Sample project](#sample-project)
- [Running without a 3D display](#running-without-a-3d-display)
- [Limitations](#limitations)
- [Related repositories](#related-repositories)

## Overview

- **Eye-tracked stereo.** Each frame the runtime returns the two eye poses and
  off-axis projections for the viewer's tracked eyes. Godot renders both views
  with its normal XR (multiview) path.
- **Two rig nodes.** `DisplayXRCamera` (camera-centric: a game camera the eyes
  move around) and `DisplayXRDisplay` (display-centric: the node is a window
  into the scene). These match the camera and display rigs of the Unity and
  Unreal plugins.
- **Any Godot renderer.** With Godot's OpenXR module on, the plugin works on
  Forward+ and Mobile (Vulkan or Direct3D 12) and on Compatibility (OpenGL).
- **Zero-copy.** Godot renders straight into the runtime's swapchain images.
  The runtime weaves them into the window.
- **2D/3D switching** from script, with signals for the result.
- **Eye tracking** from script: the tracked eye and viewer positions, managed
  or manual tracking, and a signal when tracking starts or stops.
- **Atlas capture**: saves the frame the runtime weaves (all views) as a PNG.
- **Stereo shaders**: per-eye values in your own shaders, and a ready-made
  shader for side-by-side or top-bottom stereo images.
- **Launcher manifest on export**: a Windows export also writes the
  `.displayxr.json` file and icons the DisplayXR shell lists apps by.
- **Editor gizmos** for the convergence plane and the virtual display, and
  configuration warnings on the rig nodes.
- **Falls back to 2D** when there is no runtime, no display, or an unsupported
  renderer. The rig node then renders as a normal camera.

The plugin has two paths to the runtime. With *XR > OpenXR > Enabled* on, it
rides on Godot's own OpenXR module and adds the DisplayXR extensions to its
session: any renderer, and the path for other platforms. With it off, the
plugin runs its own session (Windows, Direct3D 12 only), as the Unreal plugin
does. See [docs/Architecture.md](docs/Architecture.md).

## Requirements

- Godot 4.8 or later (the XR camera API the plugin uses is new in 4.8).
- Windows 10/11, 64-bit.
- With Godot's OpenXR module on: Forward+ or Mobile on Vulkan or Direct3D 12,
  or Compatibility. With it off: Forward+ or Mobile on Direct3D 12.
- The DisplayXR runtime installed and set as the active OpenXR runtime
  (see [displayxr-runtime](https://github.com/DisplayXR/displayxr-runtime)).

To build the plugin:

- Visual Studio 2022 (or its Build Tools) with the C++ workload and a Windows SDK.
- Python 3 and SCons (`pip install scons`).

## Building

```bat
git clone --recurse-submodules <this repository>
cd displayxr-godot
python -m SCons target=template_debug
python -m SCons target=template_release
```

The DLLs land in `project/addons/displayxr/bin/`. Linux and Android build the
same way (`platform=linux` or `platform=android arch=arm64`; Android needs
`ANDROID_HOME` and an NDK, `ndk_version=...`). `godot-cpp` is a submodule
pinned to `10.0.0-stable`; it is built against `api/extension_api-4-8.json`,
the API dump of Godot 4.8 (`godot --dump-extension-api`).

## Adding the plugin to a project

1. Copy `project/addons/displayxr/` (with the built DLLs in `bin/`) into your
   project's `addons/` folder.
2. In **Project Settings**:
   - *XR > Shaders > Enabled*: on (Godot compiles its multiview shaders only
     with this on).
   - *XR > OpenXR > Enabled*: on to use Godot's OpenXR module (any renderer
     and driver). Off to use the plugin's own session, which then needs
     *Rendering > Rendering Device > Driver (Windows)* = `d3d12` and Forward+
     or Mobile. Godot's `--xr-mode on` command-line argument turns the
     OpenXR module on for one run. Do not use `--xr-mode off`: it also turns
     off the XR shaders that the plugin's own session needs.
3. Restart the editor so it loads the extension.

With the OpenXR module on, Godot needs no XR code in your scripts: it starts
OpenXR itself, and the rig node turns XR on for its viewport. Godot's
*XR > OpenXR* settings (form factor, view configuration, reference space)
can stay at their defaults.

## Scene setup

Add an `XROrigin3D` and, under it, one of the rig nodes. The rig node is an
`XRCamera3D`: place and move it like any camera. It starts DisplayXR when the
scene starts (`auto_start`), makes itself the current camera, and turns on XR
for its viewport.

```
Main (Node3D)
└── XROrigin3D
    └── DisplayXRCamera
```

### DisplayXRCamera (camera-centric)

The node is a normal game camera; eye tracking moves the two eyes around it.

| Property | Default | Meaning |
|---|---|---|
| `convergence_distance` | 1.0 | Distance (world units) of the plane with no parallax; objects there sit on the display surface. 0 = infinity. |
| `vertical_fov` | 60° | Vertical field of view. |
| `scale_depth_with_convergence` | off | On: head motion is scaled so views keep the physical viewing angles at any convergence distance. |
| `ipd_factor` | 1.0 | Eye separation scale. |
| `parallax_factor` | 1.0 | Head-motion parallax scale. |

### DisplayXRDisplay (display-centric)

The node is the centre of a virtual window into the scene; the scene sits
behind it (−Z). The viewer looks through the display as through a window.

| Property | Default | Meaning |
|---|---|---|
| `virtual_display_height` | 0 | Height of the virtual window in world units. 0 = the display's physical height (one unit = one metre). |
| `perspective_factor` | 1.0 | Scales the eye positions (object perspective). |
| `ipd_factor` | 1.0 | Eye separation, 0–1. |
| `parallax_factor` | 1.0 | Head-motion parallax, 0–1. |

Both nodes have `auto_start` (default on). With it off, call `start()` on the
node when you want DisplayXR to start.

### Several rigs

A scene can have more than one rig node, for example a `DisplayXRCamera` for
play and a `DisplayXRDisplay` for a tabletop view. The current camera's rig
drives the views: call `make_current()` on another rig node to switch. A rig
node with `auto_start` off joins once DisplayXR runs, so it is ready to be
made current.

The rig nodes show a warning in the Scene dock when the project cannot run
3D: *XR > Shaders* off, or, for the plugin's own session, a renderer other
than Forward+ or Mobile on Direct3D 12.

### Editor gizmos

In the 3D editor, `DisplayXRCamera` shows its convergence plane (cyan): the
plane that sits on the display surface. `DisplayXRDisplay` shows the virtual
display (orange) and the frustum from the nominal viewer position. The editor
does not run DisplayXR, so it draws them for a 16:9 display, 0.194 m tall,
viewed from 0.6 m.

## Script API

The interface is registered with the XR server as `"DisplayXR"`:

```gdscript
var xr := XRServer.find_interface("DisplayXR")
if xr and xr.is_initialized():
    xr.display_mode_changed.connect(func(is_3d): print("3D" if is_3d else "2D"))
    xr.request_display_mode(false)   # ask for 2D
```

| Method | Returns |
|---|---|
| `is_display_3d()` | `true` while the display is in a 3D mode. |
| `request_display_mode(mode_3d: bool)` | Sends the request; the answer arrives as a signal. |
| `get_display_info()` | Dictionary, see below. |
| `is_eye_tracking()` | `true` while the eyes are tracked. |
| `request_eye_tracking_mode(manual: bool)` | Managed (`false`, the usual default): the display's tracker smooths the eyes and handles losing them. Manual (`true`): unfiltered eye positions; the app reacts to `eye_tracking_changed` itself. Returns `false` if the display does not offer the mode. |
| `get_eye_positions()` | `PackedVector3Array`: the left and right eye relative to the current rig node, in its local space. Empty before the first frame. |
| `get_viewer_position()` | `Vector3`: the point between the eyes, in the rig node's local space. Use `rig.to_global()` for world space. |
| `get_physical_eye_positions()` | `PackedVector3Array`: the eyes in metres from the display centre (+X right, +Y up, +Z towards the viewer), whatever the rig. |
| `capture_atlas(path_prefix := "", projection_only := false)` | Saves the next woven frame's atlas (all views tiled) as `<path_prefix>_atlas_<views>_<cols>x<rows>.png`. The default prefix is `user://displayxr_<date-time>`. `projection_only` leaves out layers drawn on top of the 3D views. Returns a Dictionary (`path_prefix`, `atlas_size`, `view_size`, `tiles`), empty if the runtime cannot capture. |
| `is_session_running()` | `true` while the OpenXR session runs. |

`get_display_info()` keys:

| Key | Value |
|---|---|
| `valid` | `false` until the display has been identified. |
| `size_meters`, `size_pixels` | The physical display. |
| `nominal_viewer` | The design viewing position, metres from the display centre. |
| `recommended_view_scale` | View size as a fraction of the window, for the 3D mode. |
| `desktop_position` | The display's top-left corner on the desktop (if known). |
| `modes` | Array of Dictionaries: `index`, `name`, `view_count`, `tiles`, `view_scale`, `is_3d`, `active`. |
| `eye_tracking_modes` | `PackedStringArray`: `"managed"`, `"manual"`, or empty if the display has no eye tracking. |
| `default_eye_tracking_mode` | The mode the display starts in (only with eye tracking). |
| `can_capture_atlas` | `true` if `capture_atlas()` works with this runtime. |
| `render_size`, `view_count` | What Godot renders now (per view). |
| `path` | `"openxr_module"` or `"d3d12_direct"`. |

| Signal | When |
|---|---|
| `display_mode_changed(is_3d)` | The display changed mode (or was already in the requested one). |
| `display_mode_request_denied(requested_3d, reason)` | The runtime refused a request. Reason 7 means the window is hidden; the runtime applies the request when the window is seen again. |
| `eye_tracking_changed(is_tracking)` | The runtime found or lost the viewer's eyes. |
| `session_stopped` | The runtime stopped the session. |
| `session_lost` | The session was lost; the game continues in 2D. |

## Stereo shaders

`res://addons/displayxr/shaders/displayxr_stereo.gdshaderinc` gives spatial
shaders per-eye values. The eye is Godot's `VIEW_INDEX`; in 2D only the left
eye's view is shown.

```glsl
shader_type spatial;
#include "res://addons/displayxr/shaders/displayxr_stereo.gdshaderinc"

uniform sampler2D photo : source_color;

void fragment() {
    ALBEDO = texture(photo, DXR_SIDE_BY_SIDE_UV(UV)).rgb;   // this eye's half
    EMISSION = DXR_STEREO_SELECT(vec3(0.0), vec3(0.1));     // left, right
}
```

| Name | What it does |
|---|---|
| `DXR_STEREO_SELECT(left, right)` | `left` for the left eye (and in 2D), `right` for the right eye. |
| `DXR_SIDE_BY_SIDE_UV(uv)` | This eye's half of a side-by-side image (left eye on the left). |
| `DXR_TOP_BOTTOM_UV(uv)` | This eye's half of a top-bottom image (left eye on top). |
| `dxr_side_by_side_uv(uv, right_eye)`, `dxr_top_bottom_uv(uv, right_eye)` | The same, for use outside `vertex()` / `fragment()`. |

`stereo_image.gdshader` puts a stereo photo or video frame on a mesh (a
`QuadMesh`, for example): set `stereo_image`, `layout` (side by side or
top-bottom) and `swap_eyes` for right-eye-first images.

## Exporting for the DisplayXR shell

The DisplayXR shell lists the apps that have a manifest next to their
executable. When you export for Windows, the plugin writes it:

- `<Game>.displayxr.json` (name, id, type `3d`, category, display mode,
  description, icons);
- `<Game>.png` and, if set, `<Game>_sbs.png` (the 3D icon), converted from
  the project's images.

The values come from *Project Settings > DisplayXR > App Manifest*:

| Setting | Default | Meaning |
|---|---|---|
| `write_on_export` | on | Write the manifest and icons on a Windows export. |
| `name` | the project name | Shown in the shell (1–64 characters). |
| `id` | from the project name | Lowercase letters, digits and `-`, up to 32 characters. |
| `category` | `app` | `app`, `demo`, `tool`, `test`, or your own. |
| `display_mode` | `auto` | The display mode at launch. `auto` lets the runtime choose. |
| `description` | the project description | Up to 256 characters. |
| `icon` | the project icon | PNG, JPEG, WebP or SVG. |
| `icon_3d` | none | A stereo icon (needs `icon`). |
| `icon_3d_layout` | `sbs-lr` | `sbs-lr`, `sbs-rl`, `tb` or `bt`. |

## Project settings

| Setting | Default | Meaning |
|---|---|---|
| `displayxr/window/move_to_display` | on | Move the game window to the 3D display at start. |
| `displayxr/window/fullscreen_on_display` | on | Make it fullscreen there. |
| `displayxr/rendering/disable_vsync` | on | Turn Godot's vsync off while DisplayXR runs (the runtime paces frames). |
| `displayxr/window/per_monitor_dpi_aware` | on | Make the game per-monitor DPI aware at start, so the window lands on the 3D display at the right size on mixed-DPI desktops. |

The app manifest settings are under [Exporting for the DisplayXR shell](#exporting-for-the-displayxr-shell).

## Sample project

`project/` is a small scene with objects in front of, at, and behind the
convergence plane. Open it in Godot 4.8 and run it.

| Key | Action |
|---|---|
| V | Switch the display between 2D and 3D |
| R | Switch between the camera rig and the display rig |
| T | Switch eye tracking between managed and manual |
| W A S D / Q E | Move the camera |
| Up / Down | Convergence distance |
| F1 | Print the display info and the viewer position |
| F2 | Capture the atlas to `user://` |
| Esc | Quit |

## Running without a 3D display

The runtime's simulated display shows the two views side by side in the window:

```bat
set DXR_PLUGIN_EXCLUSIVE=sim-display
set SIM_DISPLAY_OUTPUT=sbs
Godot_v4.8-stable_win64_console.exe --path project
```

`project/tests/smoke_test.tscn` runs the sample, switches between 2D and 3D a
few times, and checks that the render target follows. Along the way it reads
the eye positions, requests an eye tracking mode, captures the atlas, switches
to the display rig and back, and draws a quad with the stereo image shader.
Exit code 0 = pass, 1 = a check failed, 2 = DisplayXR did not start:

```bat
Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
```

The plugin logs to Godot's output with a `DisplayXR:` prefix.

## Limitations

- Windows is the tested platform. Linux and Android build (OpenXR module path)
  but are not tried on a 3D display yet; macOS is not built.
- On the OpenXR module path Godot renders both views in 2D too (the runtime
  shows the first). The plugin's own session renders one.
- Stereo (two views). Multi-view modes beyond two views are not used.
- 2D `CanvasLayer` UI is not shown while 3D runs; put UI in the 3D scene.
- No 3D preview in the editor (the gizmos show the rig); run the project to
  see 3D.
- The manifest is written for Windows exports only.
- Godot's separate render thread mode is not supported; use the default (Safe).
- If Godot renders on a different GPU than the runtime asks for, the plugin
  warns. Choose the GPU with Godot's `--gpu-index`.
- Hand tracking and controllers: on the OpenXR module path, Godot's own OpenXR
  input (the action map, and hand tracking where the runtime offers it) works
  as with any runtime; the plugin adds nothing to it. The plugin's own session
  does not expose them yet.

## Related repositories

- [displayxr-runtime](https://github.com/DisplayXR/displayxr-runtime): the OpenXR runtime
- [displayxr-unity](https://github.com/DisplayXR/displayxr-unity): Unity plugin
- [displayxr-unreal](https://github.com/DisplayXR/displayxr-unreal): Unreal plugin

## License

Apache-2.0. See [LICENSE](LICENSE).
