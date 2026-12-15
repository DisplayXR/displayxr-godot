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
- **Zero-copy.** Godot renders straight into the runtime's swapchain images on
  its own D3D12 device and queue. The runtime weaves them into the window.
- **2D/3D switching** from script, with signals for the result.
- **Falls back to 2D** when there is no runtime, no display, an unsupported
  renderer or thread model, or the runtime is on another GPU than Godot, and
  when the session is lost or stays stopped. The rig node then renders as a
  normal camera.

The plugin loads the DisplayXR runtime directly. It does not use Godot's
OpenXR module, which must stay off. See [docs/Architecture.md](docs/Architecture.md).

## Requirements

- Godot 4.8 or later (the XR camera API the plugin uses is new in 4.8).
- Windows 10/11, 64-bit.
- The **Forward+** or **Mobile** renderer on the **Direct3D 12** driver.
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

The DLLs land in `project/addons/displayxr/bin/`. `godot-cpp` is a submodule
pinned to `10.0.0-stable`; it is built against `api/extension_api-4-8.json`,
the API dump of Godot 4.8 (`godot --dump-extension-api`).

## Adding the plugin to a project

1. Copy `project/addons/displayxr/` (with the built DLLs in `bin/`) into your
   project's `addons/` folder.
2. In **Project Settings**:
   - *Rendering > Renderer > Rendering Method*: Forward+ or Mobile.
   - *Rendering > Rendering Device > Driver (Windows)*: `d3d12`.
   - *XR > Shaders > Enabled*: on (Godot compiles its multiview shaders only
     with this on).
   - *XR > OpenXR > Enabled*: off.
3. Restart the editor so it loads the extension.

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
| `get_display_info()` | Dictionary: `valid`, `size_meters`, `size_pixels`, `nominal_viewer`, `recommended_view_scale`, `desktop_position` (if known), `modes` (array), `render_size`, `view_count`. |
| `is_eye_tracking()` | `true` while the eyes are tracked. |
| `is_session_running()` | `true` while the OpenXR session runs. |

| Signal | When |
|---|---|
| `display_mode_changed(is_3d)` | The display changed mode (or was already in the requested one). |
| `display_mode_request_denied(requested_3d, reason)` | The runtime refused a request. Reason 7 means the window is hidden; the runtime applies the request when the window is seen again. |
| `session_stopped` | The runtime stopped the session. If it does not start it again within 3 s, the game continues in 2D. |
| `session_lost` | The session was lost; the game continues in 2D. |

## Project settings

| Setting | Default | Meaning |
|---|---|---|
| `displayxr/window/move_to_display` | on | Move the game window to the 3D display at start, or once the runtime knows where the display is. |
| `displayxr/window/fullscreen_on_display` | on | Make it fullscreen there. |
| `displayxr/rendering/disable_vsync` | on | Turn Godot's vsync off while the session runs (the runtime paces frames). |

## Sample project

`project/` is a small scene with objects in front of, at, and behind the
convergence plane. Open it in Godot 4.8 and run it.

| Key | Action |
|---|---|
| V | Switch the display between 2D and 3D |
| W A S D / Q E | Move the camera |
| Up / Down | Convergence distance |
| F1 | Print the display info |
| Esc | Quit |

## Running without a 3D display

The runtime's simulated display shows the two views side by side in the window:

```bat
set DXR_PLUGIN_EXCLUSIVE=sim-display
set SIM_DISPLAY_OUTPUT=sbs
Godot_v4.8-stable_win64_console.exe --path project
```

`project/tests/smoke_test.tscn` runs the sample, switches between 2D and 3D a
few times, and checks that the render target follows. It exits with 0 on
success:

```bat
Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
```

The plugin logs to Godot's output with a `DisplayXR:` prefix.

## Limitations

- Windows and Direct3D 12 only. Vulkan, Linux, macOS and Android are not done yet.
- Stereo (two views). Multi-view modes beyond two views are not used.
- 2D `CanvasLayer` UI is not shown while 3D runs; put UI in the 3D scene.
- No 3D preview in the editor's 3D viewport. Run the project to see 3D; a
  game run from the editor shows 3D in the editor's Game tab while that tab
  is on the 3D display (the window is not moved there).
- Godot's separate render thread mode is not supported: with it (the project
  setting or `--render-thread separate`) DisplayXR does not start and the game
  runs in 2D. Use the default (Safe).
- Godot and the runtime must render on the same GPU. On a machine with
  several GPUs the plugin asks the runtime for Godot's GPU
  (`DXR_D3D_FORCE_GPU`, unless it is already set); if the runtime still uses
  another one, the game runs in 2D. Choose Godot's GPU with `--gpu-index` or
  in Windows' graphics settings.
- Hand tracking and controllers are not exposed yet.

## Related repositories

- [displayxr-runtime](https://github.com/DisplayXR/displayxr-runtime): the OpenXR runtime
- [displayxr-unity](https://github.com/DisplayXR/displayxr-unity): Unity plugin
- [displayxr-unreal](https://github.com/DisplayXR/displayxr-unreal): Unreal plugin

## License

Apache-2.0. See [LICENSE](LICENSE).
