# DisplayXR — Godot Plugin

Godot plugin for rendering on eye-tracked 3D light field displays through the
DisplayXR OpenXR runtime. It is a GDExtension that adds an XR interface and two
camera nodes, in the same shape as the DisplayXR Unity and Unreal plugins.

**Status:** first version. Godot 4.8 or later on Windows: on Godot's OpenXR
module (Vulkan, Direct3D 12 or OpenGL) or on the plugin's own session
(Direct3D 12). Linux, macOS and Android builds run on Godot's OpenXR module
and are not tried on a 3D display yet.

New to the plugin? [docs/QuickStart.md](docs/QuickStart.md) goes from an
empty project to 3D in six steps, and lists where the logs are and what the
common log lines mean.

## Contents

- [Overview](#overview)
- [Requirements](#requirements)
- [Building](#building)
- [Adding the plugin to a project](#adding-the-plugin-to-a-project)
- [Scene setup](#scene-setup)
- [Project check](#project-check)
- [Script API](#script-api)
- [Using the plugin from C#](#using-the-plugin-from-c)
- [Depth-aware cursor](#depth-aware-cursor)
- [Display zone](#display-zone)
- [Local2D layers](#local2d-layers)
- [Hands and controllers](#hands-and-controllers)
- [Stereo shaders](#stereo-shaders)
- [Exporting for the DisplayXR shell](#exporting-for-the-displayxr-shell)
- [Exporting for Android](#exporting-for-android)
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
- **Any Godot renderer.** With Godot's OpenXR module on, the plugin works on
  Forward+ and Mobile (Vulkan or Direct3D 12) and on Compatibility (OpenGL).
- **Zero-copy.** Godot renders straight into the runtime's swapchain images.
  The runtime weaves them into the window.
- **2D/3D switching** from script, with signals for the result. The switch
  is smooth: the stereo eases out before 2D and back in after 3D.
- **Eye tracking** from script: the tracked eye and viewer positions, managed
  or manual tracking, and a signal when tracking starts or stops.
- **Atlas capture**: saves the frame the runtime weaves (all views) as a PNG.
- **Stereo shaders**: per-eye values in your own shaders, and a ready-made
  shader for side-by-side or top-bottom stereo images.
- **2D UI in 3D**: `DisplayXRWindowUI`, a `CanvasLayer` the runtime draws over
  the 3D views, at a depth you choose.
- **Mouse picking in stereo**: `mouse_entered`, `input_event` and the rest
  reach physics bodies with the ray through the views the display shows.
- **Auto convergence**: `DisplayXRAutoConvergence` keeps the scene in a
  comfortable depth range, as the Unity plugin's component does.
- **Launcher manifest on export**: a Windows export also writes the
  `.displayxr.json` file and icons the DisplayXR shell lists apps by.
- **Editor gizmos** for the convergence plane and the virtual display, and
  configuration warnings on the rig nodes.
- **Editor tools**: a menu that adds a ready-made rig, node icons, and a
  project check that lists what the project needs and fixes the settings.
- **Falls back to 2D** when there is no runtime, no display, an unsupported
  renderer or thread model, or the runtime is on another GPU than Godot, and
  when the session is lost or stays stopped. The rig node then renders as a
  normal camera.

The plugin has two paths to the runtime. With *XR > OpenXR > Enabled* on, it
rides on Godot's own OpenXR module and adds the DisplayXR extensions to its
session: any renderer, and the path for other platforms. With it off, the
plugin runs its own session (Windows, Direct3D 12 only), as the Unreal plugin
does. See [docs/Architecture.md](docs/Architecture.md).

## Requirements

- Godot 4.8 or later (the XR camera API the plugin uses is new in 4.8).
- Windows 10/11, 64-bit. Also built for Linux x86_64, macOS 11 or later
  and Android arm64 (Godot's OpenXR module only; see
  [Limitations](#limitations)).
- With Godot's OpenXR module on: Forward+ or Mobile on Vulkan or Direct3D 12
  (Metal on macOS), or Compatibility (not on macOS). With it off: Forward+ or
  Mobile on Direct3D 12.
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

The DLLs land in `project/addons/displayxr/bin/`. Linux, macOS and Android
build the same way (`platform=linux`, `platform=macos` on a Mac, which makes
a universal `.framework` for macOS 11 or later, or `platform=android
arch=arm64`; Android needs `ANDROID_HOME` and an NDK, `ndk_version=...`). `godot-cpp` is a submodule
pinned to `10.0.0-stable`; it is built against `api/extension_api-4-8.json`,
the API dump of Godot 4.8 (`godot --dump-extension-api`).

## Adding the plugin to a project

1. Download `displayxr-godot-<version>.zip` from the repository's
   [Releases](https://github.com/DisplayXR/displayxr-godot/releases) and
   unzip it into your project's folder, so the plugin lands in
   `addons/displayxr/` (the Windows libraries are signed). Or build it (see
   [Building](#building)) and copy `project/addons/displayxr/`, with the
   libraries in `bin/`, into your project's `addons/` folder.
   On macOS the `.framework` is neither signed nor notarized, so Gatekeeper
   blocks it in a downloaded zip: in the project's folder run
   `xattr -dr com.apple.quarantine addons/displayxr` once after unzipping.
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

### Adding a rig from the editor

The 3D editor's toolbar has a **DisplayXR** menu, and the Scene dock's
right-click menu has the same items:

- **Add Camera-Centric Rig**: an `XROrigin3D` with a `DisplayXRCamera`.
- **Add Display-Centric Rig**: an `XROrigin3D` with a `DisplayXRDisplay`.

The rig goes under the selected node (the scene root if nothing is selected)
and is selected afterwards. On an `XROrigin3D`, or on a camera under one, only
the rig node is added, next to the others. Every rig property keeps its
default, as with the Unity plugin's rig menu items. With no scene open, the
`XROrigin3D` becomes the root of a new scene. **Edit > Undo** removes the rig.

### DisplayXRCamera (camera-centric)

The node is a normal game camera; eye tracking moves the two eyes around it.

| Property | Default | Meaning |
|---|---|---|
| `convergence_distance` | 1.0 | Distance (world units) of the plane with no parallax; objects there sit on the display surface. 0 = infinity. |
| `vertical_fov` | 60° | Vertical field of view. |
| `scale_depth_with_convergence` | on | On: head motion is scaled so views keep the physical viewing angles at any convergence distance, as in the Unity and Unreal plugins. Off: one metre of head motion is one world unit, so a far convergence looks flat. |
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
node when you want DisplayXR to start. `stereo_object_picking` (default on)
is described under [Mouse picking](#mouse-picking).

When the runtime stops or loses the plugin's own session (a screen lock,
another app taking the display), the game goes on in 2D. With
`restart_on_focus` (default on) the rig that was current starts DisplayXR
again when the game window gets the focus back. Off, or while the window
keeps the focus, call `start()` on the rig yourself. A game that stopped
DisplayXR with `uninitialize()` is not restarted.

`uninitialize()` on the interface stops DisplayXR at once: the game goes on
in plain 2D with no easing. For a smooth stop, call
`request_display_mode(false)` first, then `uninitialize()` (deferred) once
`display_mode_changed` reports 2D. If `is_display_3d()` is already false, no
signal comes: call `uninitialize()` directly.

When DisplayXR is not running (in the editor, or after a fall back to 2D) the
node is an ordinary camera with the same framing: `DisplayXRCamera` at its
`vertical_fov`, `DisplayXRDisplay` as seen from the display's nominal viewer
position.

### Several rigs

A scene can have more than one rig node, for example a `DisplayXRCamera` for
play and a `DisplayXRDisplay` for a tabletop view. The current camera's rig
drives the views: call `make_current()` on another rig node to switch. A rig
node with `auto_start` off joins once DisplayXR runs, so it is ready to be
made current.

The rig nodes show a warning in the Scene dock when the project cannot run
3D: *XR > Shaders* off, or, for the plugin's own session, a renderer other
than Forward+ or Mobile on Direct3D 12.

### Mouse picking

Godot's physics object picking does not work in a stereo view: it warns and
turns itself off. While a rig node renders DisplayXR's views and its viewport
has *Physics Object Picking* on, the rig does the picking instead, with the
ray from between the eyes through the display. Physics bodies get the same
calls as with Godot's own picking: `mouse_entered` / `mouse_exited`,
`input_event` (the pressed button keeps sending to the body it went down on)
and `_input_event`. Turn `stereo_object_picking` off to leave picking to
Godot.

For your own rays, the rig nodes have stereo versions of the `Camera3D`
methods. Screen points are in the main viewport's 2D units, as input events
are (see [2D units](#2d-units)); `eye` is `DisplayXRRig.EYE_CENTER` (default),
`EYE_LEFT` or `EYE_RIGHT`:

| Method | Returns |
|---|---|
| `project_stereo_ray_origin(screen_point, eye)` | Where the ray for that point starts. |
| `project_stereo_ray_normal(screen_point, eye)` | Its direction. |
| `project_stereo_position(screen_point, z_depth, eye)` | The world point at `z_depth` in front of the eye. |
| `unproject_stereo_position(world_point, eye)` | The screen point of a world point. |
| `is_stereo_position_behind(world_point, eye)` | `true` if the point is behind the eye. |
| `get_eye_transform(eye)` | The eye's pose in the world. |

While DisplayXR is not running they give the plain camera's answer.
`Camera3D.project_ray_*` know nothing of the eyes' frusta while XR renders the
window; use the stereo versions.

### Auto convergence

`DisplayXRAutoConvergence` goes under a `DisplayXRCamera`. Each frame it
sets the rig's `convergence_distance` (and, with `drive_stereo_strength`,
lowers `ipd_factor`) so the scene's depth stays within comfortable limits on
the display. It is a port of the Unity plugin's component, with the same
defaults.

| Property | Default | Meaning |
|---|---|---|
| `mode` | Auto | `MODE_AUTO` and `MODE_RAYCAST` sample the scene with a grid of physics rays; `MODE_TARGET` converges on `target`. `MODE_DEPTH` falls back to rays (see below). |
| `target` | none | The `Node3D` to converge on in Target mode (its meshes' bounds). |
| `drive_stereo_strength` | on | Lower `ipd_factor` when the depth range is too deep for the limits. |
| `min_convergence_distance`, `max_convergence_distance` | 0.3 m, 100 m | The range it drives in. |
| `time_constant` | 1.2 s | How quickly it follows. |
| `depth_scale`, `front_cap_degrees`, `behind_cap_degrees` | 1, 0.6°, 1.2° | The comfort limits, in degrees of disparity at the viewer. |
| `collision_mask`, `ignore_nearer_than`, `raycast_max_distance` | all, 0, 1000 | What the rays see. Objects need collision shapes. |

The comfort limits assume a fixed eye separation, so with the rig's
`scale_depth_with_convergence` on (the default) they are approximate, and
the node warns once, as in the Unity plugin. Turn it off on the rig for exact
limits.

`reset_convergence()` jumps to the next measurement (after a cut or a
teleport). The authored `convergence_distance` and `ipd_factor` come back
when the node leaves the tree or is disabled. The rays need physics bodies:
a scene without collision shapes is seen as sky, and the node holds.
Depth-buffer sampling (Unity's Depth mode) is not available: Godot does not
tell a compositor effect which part of the target it renders on the OpenXR
module path, and the Compatibility renderer has no compositor effects.

### 2D UI: DisplayXRWindowUI

Godot draws no 2D canvas into a stereo view, so a plain `CanvasLayer`
disappears while 3D runs. Use a `DisplayXRWindowUI` instead: it is a
`CanvasLayer`, and while DisplayXR runs, the runtime draws its canvas over
the 3D views across the whole window. Its Controls get input as in any
`CanvasLayer`.

| Property | Default | Meaning |
|---|---|---|
| `disparity` | 0 | Depth of the UI as a fraction of the window width: 0 = on the display surface, positive = behind it. |
| `resolution_scale` | 1 | The UI is drawn at the window size times this. |

`is_layered()` is `true` while the runtime draws it. Without DisplayXR it is
an ordinary `CanvasLayer`.

### 2D units

Godot sizes an XR viewport to its render target, so while DisplayXR runs the
main viewport's 2D units (its visible rect, which Controls anchor to) are the
render target's pixels, not the window's. The plugin sets the root's global
canvas transform to window / render target, so mouse events arrive in those
units too, and `get_viewport().get_screen_transform()` turns them into window
pixels. The plugin owns that transform while DisplayXR runs: a value the game
sets is overwritten each frame, and the game's own value comes back when
DisplayXR stops.

- On Godot's OpenXR module path the render target is the swapchain, which
  keeps one size for the session, so the 2D units stay put across a 2D/3D
  switch. Godot renders only a region of it per view: the view size of the
  display mode, or of the display zone (`get_display_info().render_size`).
- On the plugin's own session it is the window's size in every display
  mode (`displayxr/rendering/keep_2d_size`, on by default), so Controls keep
  their size when the display switches between 2D and 3D. In 3D the 3D scene
  renders at the view size of the mode (at most the window's) through the
  root viewport's 3D resolution scale (the game's own `scaling_3d_scale`
  times the view's share of the window), and Godot scales it up into the
  render target. When the window is a
  whole multiple of the view (half of it on a display with two views side by
  side), Godot's default bilinear scaling is swapped for nearest: the runtime
  scales the target back down to the view, so the views get the rendered
  pixels unchanged. Godot's automatic texture mipmap bias for that scale is
  taken back out, so textures look as they would at the view size. The
  plugin sets these in the rendering server only: the root viewport's
  properties keep the game's values, a value the game changes applies at
  once (combined as above in 3D), and `get_display_info().render_3d` reports
  what Godot renders with. In 2D and when DisplayXR stops the game's own
  settings render again. With the setting off the render target is the view size,
  and fixed-size Controls show larger in 3D than in 2D and change size at
  each switch. A display zone does not change the render target: the runtime
  scales the views into the zone.

  The setting costs video memory, not frame time: the render target and the
  swapchain images behind it are the window's size rather than the view's.
  On an 8K display (a 7680x4320 window, 3840x2160 views) that is about
  760 MiB more. On a GPU with little memory, turn it off.

The zone's rect is in window pixels and a `DisplayXRLocal2D` rect in
fractions of the window, so both stay put on the screen when the units
change.

### Editor gizmos

In the 3D editor, `DisplayXRCamera` shows its convergence plane (cyan): the
plane that sits on the display surface. `DisplayXRDisplay` shows the virtual
display (orange) and the frustum from the nominal viewer position. The editor
does not run DisplayXR, so it draws them for a 16:9 display, 0.194 m tall,
viewed from 0.6 m.

## Project check

**Project > Tools > DisplayXR Project Check** (also in the 3D editor's
**DisplayXR** menu) lists what DisplayXR needs from the project, one rule a
row, worst first: error, warning, note, passed, and greyed out where a rule
does not apply to the project's path. Hover a row for why the rule exists.
Where the fix is a setting change, **Fix** makes it and saves the project
settings at once; **Edit > Undo** puts the old value back. The dialog never
changes anything by itself.

| Rule | Fails when |
|---|---|
| XR shaders | *XR > Shaders > Enabled* is off. |
| Renderer | Compatibility with *XR > OpenXR > Enabled* off (Fix turns the OpenXR module on). |
| Rendering driver on Windows | The plugin's own session with a driver other than `d3d12`. |
| OpenGL driver on Windows | Compatibility on the OpenXR module with `opengl3_angle`: Godot's OpenXR module does not run on ANGLE. |
| OpenXR view configuration | Not *Stereo* (OpenXR module). |
| OpenXR form factor | Not *Head Mounted* (OpenXR module). |
| OpenXR startup alert | On (OpenXR module): without the runtime the game shows an error box before it falls back to 2D. |
| Render thread | *Rendering > Driver > Thread Model* is *Separate*. |
| Low processor mode | On: Godot then draws only when the scene changes. |
| V-Sync while DisplayXR runs | `displayxr/rendering/disable_vsync` off while Godot's V-Sync is on. |
| Game window on the 3D display | `displayxr/window/move_to_display` or `fullscreen_on_display` off (a note). |
| Per-monitor DPI awareness | `displayxr/window/per_monitor_dpi_aware` off. |
| Rig in the main scene | The main scene has no rig node, a rig node outside an `XROrigin3D`, or only rigs with `auto_start` off. Fix opens the main scene and adds a camera-centric rig; save the scene to keep it. |
| 2D UI in 3D | The main scene (with its instanced scenes) has a visible `CanvasLayer` that is not a `DisplayXRWindowUI` (and draws in the main viewport, no `custom_viewport`), or `Control`s or `Node2D`s on the root canvas: Godot draws no 2D into the stereo views, so they are not shown while 3D runs. A `SubViewportContainer` that shows a rig's `SubViewport` is not counted. |
| Physics object picking | Off (a note: `CollisionObject3D` mouse events need it). |
| Plugin libraries | A library in `displayxr.gdextension` is not built: Windows debug and release, and Linux, macOS or Android when the project has an export preset for them. |
| Linux, macOS and Android exports | The OpenXR module is off (the only path there), or an Android preset exports another ABI than `arm64-v8a`, has *XR Mode* Regular (a warning: that export runs in 2D), or with *XR Mode* OpenXR does not use a Gradle build or, with the client library, exports with a Min SDK under 29. A note when an OpenXR Android preset exists and the client library is not in `addons/displayxr/android/` (see [Exporting for Android](#exporting-for-android)). |
| App manifest ID | `displayxr/app_manifest/id` is not a valid id. |
| DisplayXR runtime on this machine | The active OpenXR runtime is not DisplayXR (a note; **Open** goes to the runtime's download page). |

A Windows export logs every failing error of the check as a warning, and
exports anyway.

## Script API

Scripts reach the interface with `DisplayXRInterface.get_singleton()`, also
before DisplayXR runs (an XR interface is reference-counted, so it is not
registered as an engine singleton). It is also on the XR server as
`"DisplayXR"`.

```gdscript
var xr := DisplayXRInterface.get_singleton()

func _ready() -> void:
    xr.display_mode_changed.connect(func(is_3d): print("3D" if is_3d else "2D"))
    xr.call_when_running(func(): xr.request_display_mode(false))   # ask for 2D
```

| Method | Returns |
|---|---|
| `DisplayXRInterface.is_runtime_available()` | Static: `true` if a DisplayXR runtime is installed and active. |
| `DisplayXRInterface.get_plugin_version()` | Static: the plugin's version, e.g. `"0.1.0"` (also in the log line when DisplayXR starts). |
| `is_session_running()` | `true` while the OpenXR session runs. |
| `call_when_running(callable)` | Calls it now if the session runs, else once when it starts (`session_started`). |
| `is_display_3d()` | `true` while the display is in a 3D mode. |
| `request_display_mode(mode_3d: bool)` | Starts a smooth switch: from 3D the stereo (eye separation and head parallax) eases to flat, then the display goes 2D; to 3D the display switches first, then the stereo eases in. A switch to 3D the app did not ask for (another app, a restore from minimized) eases in too, and so does the 3D when DisplayXR starts over the game's 2D picture (stopped and started again, or started later from a script); after a restore or such a start, once the window has shown for 0.3 s. A window covered by others (Show Desktop) gets its 3D back from the runtime with no event, so that one does not ease. The answer arrives as a signal. Before the session runs, the request waits for it. |
| `is_mode_switching()` | `true` while a switch eases in or out. |
| `mode_switch_seconds` | Property: how long the easing takes (0.18 s; 0 = at once). |
| `get_display_info()` | Dictionary, see below. |
| `is_eye_tracking()` | `true` while the eyes are tracked. |
| `get_eye_tracking_mode()` | `EYE_TRACKING_MANAGED` or `EYE_TRACKING_MANUAL`. |
| `request_eye_tracking_mode(mode)` | Managed (the usual default): the display's tracker smooths the eyes and handles losing them. Manual: unfiltered eye positions; the app reacts to `eye_tracking_changed` itself. Returns `false` if the display does not offer the mode. |
| `get_eye_positions()` | `PackedVector3Array`: the left and right eye relative to the current rig node, in its local space. Empty before the first frame. |
| `get_viewer_position()` | `Vector3`: the point between the eyes, in the rig node's local space. Use `rig.to_global()` for world space. |
| `get_physical_eye_positions()` | `PackedVector3Array`: the eyes in metres from the display centre (+X right, +Y up, +Z towards the viewer), whatever the rig. |
| `capture_atlas(path_prefix := "", projection_only := true)` | Saves the next woven frame's atlas (all views tiled) as `<path_prefix>_atlas_<tiles>_<cols>x<rows>.png` (`tiles` = cols × rows). The default prefix is `<Pictures>/DisplayXR/<project name>-<n>`, numbered after the captures already there, as in the Unity plugin. `projection_only` leaves out layers drawn on top of the 3D views (`DisplayXRWindowUI`). Returns a Dictionary (`path`, `path_prefix`, `atlas_size`, `view_size`, `tiles`), empty if the runtime cannot capture. The sizes are the runtime's when asked (on Godot's OpenXR module path, its per-view swapchain); the PNG holds the views rendered and can be smaller. |

`get_display_info()` keys:

| Key | Value |
|---|---|
| `valid` | `false` until the display has been identified. |
| `size_meters`, `size_pixels` | The physical display. |
| `nominal_viewer` | The design viewing position, metres from the display centre. |
| `recommended_view_scale` | View size as a fraction of the window, for the 3D mode. |
| `desktop_position`, `panel_confirmed` | The display's top-left corner on the desktop, and whether a 3D panel was found there (both only if known). |
| `max_view_size` | The largest view the runtime renders (if known). |
| `modes` | Array of Dictionaries: `index`, `name`, `view_count`, `tiles`, `view_scale`, `is_3d`, `active`. |
| `eye_tracking_modes` | `PackedStringArray`: `"managed"`, `"manual"`, or empty if the display has no eye tracking. |
| `default_eye_tracking_mode` | The mode the display starts in (only with eye tracking). |
| `can_capture_atlas` | `true` if `capture_atlas()` works with this runtime. |
| `render_size`, `view_count` | The render target Godot draws each view into now, and how many views. On the plugin's own session with `keep_2d_size` the 3D scene renders at `render_size` times `render_3d.scaling_3d_scale`. |
| `path` | `"openxr_module"` or `"d3d12_direct"`. |
| `window` | `"game"` when the runtime presents into the game window, `"runtime"` when it shows the 3D image in a window of its own (on Android, and where the plugin could not bind the game window), and before DisplayXR has a session. |
| `render_3d` | Only while the plugin renders the main viewport's 3D scene with other settings than the game's own: `scaling_3d_scale`, `scaling_3d_mode`, `texture_mipmap_bias` and `screen_space_aa`, as Godot renders with them now (see [2D units](#2d-units) and [Limitations](#limitations)). The main viewport's own properties keep the game's values. |

| Signal | When |
|---|---|
| `session_started` | The session runs (also after the runtime restarted it, and when DisplayXR starts on Godot's OpenXR module while its session already runs). |
| `display_mode_changed(is_3d)` | The display changed mode. |
| `display_mode_request_denied(requested_3d, reason)` | The runtime refused a request. `reason` is a `ModeRequestDenial`; with `DENIED_WINDOW_HIDDEN` the runtime applies the request when the window is seen again. |
| `hardware_display_state_changed(is_3d)` | The display's 3D hardware (the lens) switched. |
| `eye_tracking_changed(is_tracking, mode)` | The runtime found or lost the viewer's eyes; `mode` is the tracking mode at that time. |
| `atlas_saved(path)` | `capture_atlas()` was accepted; the runtime writes the file at its next frame. |
| `atlas_capture_failed(message)` | `capture_atlas()` could not start. |
| `session_stopped` | The runtime stopped the session. On the plugin's own session, if it does not start again within 3 s, the game continues in 2D until the window gets the focus back (`restart_on_focus`) or the rig's `start()` is called; on the OpenXR module path Godot runs the session's lifecycle. |
| `session_lost` | The session was lost; the game continues in 2D. |
| `cursor_depth_shown_changed(shown)` | The runtime started or stopped drawing the depth cursor. |

## Using the plugin from C#

The plugin's classes are GDExtension classes, so Godot's C# bindings have no
C# types for them. C# (Godot 4.8 .NET) reaches them through Godot's generic
calls, on both paths:

- The interface: `ClassDB.ClassCallStatic("DisplayXRInterface", "get_singleton")`,
  or `XRServer.FindInterface("DisplayXR")`. Both give the same object, typed
  as `XRInterface`.
- A plugin node comes to C# as its closest built-in type: `DisplayXRCamera`
  and `DisplayXRDisplay` as `XRCamera3D`, `DisplayXRWindowUI` and
  `DisplayXRLocal2D` as `CanvasLayer`, `DisplayXRAutoConvergence` as `Node`.
  `GetClass()` and `IsClass()` give the plugin's class.
- Methods with `Call`, properties with `Get` / `Set`, signals with `Connect`
  and `Callable.From`, by the names in the class reference (`is_display_3d`,
  not `IsDisplay3D`). Enum values are their ints. A new plugin node:
  `ClassDB.Instantiate("DisplayXRWindowUI").As<CanvasLayer>()`.
- A C# script of your own on a plugin node extends that built-in type (for
  example `XRCamera3D` on a `DisplayXRCamera`); the node keeps working as
  before.

```csharp
using Godot;

public partial class Game : Node3D
{
    // Per-frame calls: a cached StringName saves a conversion each call.
    private static readonly StringName IsDisplay3D = "is_display_3d";
    private XRInterface _xr;

    public override void _Ready()
    {
        _xr = ClassDB.ClassCallStatic("DisplayXRInterface", "get_singleton").As<XRInterface>();
        _xr.Connect("display_mode_changed", Callable.From((bool is3D) => GD.Print(is3D ? "3D" : "2D")));
        _xr.Call("call_when_running", Callable.From(() => _xr.Call("request_display_mode", false)));

        var rig = GetNode<XRCamera3D>("XROrigin3D/DisplayXRCamera");
        rig.Set("convergence_distance", 1.5f);
    }

    public override void _Process(double delta)
    {
        bool is3D = _xr.Call(IsDisplay3D).AsBool();
    }
}
```

## Depth-aware cursor

With `XR_DXR_cursor_depth` (runtime spec 5 or later), the runtime draws the
mouse cursor in stereo, just in front of the content under it, while that
content pops out of the display; elsewhere the OS cursor stays the cursor.
Turn it on with `displayxr/cursor_depth/enabled` or from script:

```gdscript
var xr := DisplayXRInterface.get_singleton()
xr.set_cursor_depth_enabled(true)
xr.set_cursor_depth_source(DisplayXRInterface.CURSOR_DEPTH_SOURCE_PHYSICS)
```

| Source | Depth under the cursor |
|---|---|
| `CURSOR_DEPTH_SOURCE_AUTO` | Physics once a ray has hit a body under the cursor, for the rest of the session. Until then measured by the runtime (spec 7+; in a display zone, Physics). |
| `CURSOR_DEPTH_SOURCE_MEASURED` | The runtime matches the two rendered views under the cursor (spec 7+). |
| `CURSOR_DEPTH_SOURCE_PHYSICS` | Rays from both eyes through the cursor footprint against the 3D bodies in the current DisplayXR rig's world (`displayxr/cursor_depth/collision_mask`). |

`set_cursor_depth_hit_point(world_point)` / `clear_cursor_depth_hit_point()`
give the content point yourself for the next frame (call them every frame);
`get_cursor_depth_footprint_rays()` returns the rays to test against.
`get_cursor_depth_state()` says what happened on the last frame (`OFF`,
`UNSUPPORTED`, `IDLE`, `ON_GLASS`, `LIFTED`). While the runtime draws the
cursor the plugin sets the mouse mode to hidden (`displayxr/cursor_depth/hide_os_cursor`)
and puts it back as soon as the runtime stops drawing, the session ends, or
the feature is turned off.

## Display zone

With `XR_DXR_display_zones`, the 3D views can fill one rect of the window
instead of all of it; the rest of the window shows only `DisplayXRLocal2D` and
`DisplayXRWindowUI` layers.

```gdscript
var xr := DisplayXRInterface.get_singleton()
xr.set_display_zone(Rect2(200, 120, 800, 450), 8.0)  # window pixels, 8 px soft edge
xr.clear_display_zone()
```

The rect is in the window's client pixels, as in the Unity plugin. The views
are framed to the zone: on Godot's OpenXR module path Godot renders the
zone's view size, on the plugin's own session the render size stays the
window's and the runtime scales the views into the zone. The rig's stereo
picking and `project_stereo_*` work inside the zone, and
`is_display_zone_active()` says whether the runtime takes it. One zone: Godot
renders one XR viewport.

## Local2D layers

`DisplayXRLocal2D` is a `CanvasLayer` like `DisplayXRWindowUI`, with a `rect`
in fractions of the window (0 to 1, like Controls' anchors; empty = the whole
window), as in the Unity plugin. Anchor its Controls at the same fractions to
fill it. `get_pixel_rect()` is where it is in window pixels. While DisplayXR runs,
the part of its canvas inside the rect is composited by the runtime after the
weave, flat, at the rect's window pixels; a display that can switch part of
its lens is 2D there (one that switches only as a whole stays 3D, so keep
text large and its backdrop opaque). Where the canvas is transparent the 3D
views show through. Its Controls keep their
input. Local2D layers go over the 3D views and under the `DisplayXRWindowUI`
layers. They need `XR_DXR_local_3d_zone` (spec 4 or later); without it the node
is drawn as a `DisplayXRWindowUI` layer over the whole window (no 2D region on
the display), and `get_pixel_rect()` is empty.

## Hands and controllers

On the plugin's own session (*XR > OpenXR > Enabled* off) the plugin reads hand
tracking and controllers from the runtime and publishes them as Godot's XR
trackers, so the standard nodes work: `XRController3D`, `XRNode3D` and
`XRHandModifier3D`. Put them under the same `XROrigin3D` as the rig node.

```
XROrigin3D
├── DisplayXRCamera
├── XRController3D        tracker "right_hand", pose "aim"
└── XRNode3D              tracker "/user/hand_tracker/right"
    └── (hand mesh with an XRHandModifier3D)
```

| Tracker | Type | What it has |
|---|---|---|
| `left_hand`, `right_hand` | `XRControllerTracker` | The device bound to each hand: a `khr/simple_controller` device, or the Logitech MX Ink stylus when the runtime offers it. `get_tracker_profile()` is the bound interaction profile, `/interaction_profiles/none` while none is. |
| `/user/hand_tracker/left`, `/user/hand_tracker/right` | `XRHandTracker` | The 26 hand joints (Godot's humanoid bone axes, as on Godot's OpenXR module), their radii and flags. Pose `default` is the palm. Present only when the runtime reports a hand tracking source. |

Controller poses: `default` (the same as `aim`, as in Godot's default action
map), `aim`, `grip`, and `tip` for the stylus.

Controller inputs, under the names Godot's default action map uses plus the
stylus's own:

| Input | `khr/simple_controller` | MX Ink stylus |
|---|---|---|
| `trigger` (float) | 1 while select is pressed | tip pressure, 0 to 1 |
| `trigger_click`, `select_button` | select | the tip pressed (the runtime's threshold) |
| `menu_button` | menu | — |
| `grip` (float), `grip_click` | — | middle button pressure; `grip_click` from 0.5 |
| `ax_button`, `by_button` | — | front button, back button |
| `tip_force`, `middle_force` (float) | — | tip and middle button pressure |
| `front_click`, `front_double_tap`, `back_click`, `back_double_tap`, `docked` | — | as named |

The stylus inputs and the `tip` pose exist only when the runtime offers
`XR_LOGITECH_mx_ink_stylus_interaction`.

`XRController3D.trigger_haptic_pulse(action_name, frequency, amplitude,
duration_sec, delay_sec)` drives the device's haptic output. The action name is
not used (one output per hand), frequency 0 lets the runtime choose, amplitude
0 stops the pulse, and the delay is not supported.

**Where they land.** The runtime returns hands and controllers in the rig
frame: the current rig node's space, scaled like the views (by a camera rig's
convergence distance, a display rig's virtual display height). Each frame the
plugin publishes every pose as *(the rig node's transform relative to its
`XROrigin3D`) × (the rig-frame pose)*, with `XROrigin3D.world_scale` and the XR
server's reference frame taken out first, since `XRPose` applies them again. A
node under the rig's `XROrigin3D` therefore lands on the real hand or device in
front of the display wherever the rig moves, and `world_scale` does not change
it. The hand joints need `XR_DXR_view_rig` spec 4 for this (spec 5 under a
`DisplayXRCamera`); with an older runtime they are metres from the display, and
the log says so.

**Settings.** `displayxr/input/hand_tracking` and `displayxr/input/controllers`
(both on, as in the Unity plugin) are read when DisplayXR starts. Off, the
plugin does not enable the extension, create the action set or add the
trackers.

**On Godot's OpenXR module** the plugin adds no input: Godot's own action map
and hand tracking run, with the same tracker names.

- Controllers: Godot's default action map has no `khr/simple_controller` or MX
  Ink profile. Add them in the OpenXR action map editor (Godot 4.8 lists the
  Logitech MX Ink stylus). The runtime returns the poses in the frame of the rig
  the plugin chains on Godot's view locate, relative to the reference space's
  origin, so they land right when the rig node sits at its `XROrigin3D`'s
  origin: move the `XROrigin3D`, not the rig node.
- Hands: turn on *XR > OpenXR > Extensions > Hand Tracking*. Godot locates the
  joints without the rig, so they come back in metres in Godot's reference
  space, not in the rig frame. They line up with the scene only for a
  `DisplayXRDisplay` at the origin with the physical display height
  (`virtual_display_height` 0) and `perspective_factor` 1.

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
| `register_on_export` | off | Also register the export with DisplayXR (below). |
| `name` | the project name | Shown in the shell (1–64 characters). |
| `id` | from the project name | Lowercase letters, digits and `-`, up to 32 characters. |
| `category` | `app` | `app`, `demo`, `tool`, `test`, or your own. |
| `display_mode` | `auto` | The display mode at launch. `auto` lets the runtime choose. |
| `description` | the project description | Up to 256 characters. |
| `icon` | the project icon | PNG, JPEG, WebP or SVG. |
| `icon_3d` | none | A stereo icon (needs `icon`). |
| `icon_3d_layout` | `sbs-lr` | `sbs-lr`, `sbs-rl`, `tb` or `bt`. |

### Registering the export

With `register_on_export` on, a Windows export also writes a registered
manifest, as the Unity plugin's *Register with DisplayXR* does, so the shell
lists the export wherever it lives (not only under *Program Files*):

- `%LOCALAPPDATA%\DisplayXR\apps\<Name>.displayxr.json`: the same fields
  plus `exe_path`, the exported executable;
- `<Name>.png` and `<Name>_sbs.png` next to it.

`<Name>` is the manifest name with every character other than `A-Z`, `a-z`,
`0-9`, `.`, `_` and `-` replaced by `_` (the shell's own rule). The file name
comes from the app name only, so a file that is already there may belong to
another app:

- it points at this executable (a new export to the same place): refreshed;
- its executable no longer exists, or it cannot be read: replaced, with a log
  line;
- it points at another executable that exists: left unchanged, with a
  warning. Delete that file, or give the app another name, to register this
  export instead.

Icons whose content did not change are not rewritten, since the shell keeps
the icons of the apps it lists open.

## Exporting for Android

On Android the game runs on Godot's OpenXR module, with the DisplayXR runtime
installed on the device. In the Android export preset set:

- *XR Features > XR Mode* to **OpenXR**;
- *Gradle Build > Use Gradle Build* on (the export installs Godot's Android
  build template if the project has none; *Project > Setup Android Build...*
  installs it beforehand);
- *Architectures* to `arm64-v8a` only: the plugin's library is built for
  arm64.

The plugin then adds to the export:

- the Khronos OpenXR loader
  (`org.khronos.openxr:openxr_loader_for_android:1.1.63`, the version Godot
  4.8 names), which Godot does not bundle on Android. Its manifest lets the
  game look up the active OpenXR runtime;
- `<queries>` entries for the DisplayXR runtime's packages and its service:
  from Android 11 on, an app sees another app only if it declares it;
- `com.displayxr.force_ipc` in the application element, which puts the game
  on the runtime's service: the runtime's in-process path needs an app that
  binds its own surface, which the plugin does not do on Android yet. Check
  which path a game got with `adb logcat | grep "Hybrid mode:"`.

**The DisplayXR client library.** Each runtime release has a
`DisplayXR-Client-<version>.aar` attached. Copy it into
`addons/displayxr/android/` and the plugin adds it to the export too, with
`androidx.startup`, the one library it depends on (the newest file wins when
there are several). It wakes the runtime before the OpenXR loader looks for
it, and carries the runtime's Vulkan queue layer, which lets the runtime
refresh the 3D image at the panel's rate on some GPUs. It needs Min SDK 29
or higher, as the runtime does: Godot's default with the Mobile or Forward+
renderer on Vulkan. With Compatibility set *Gradle Build > Min SDK* to 29.

Without the client library, open the DisplayXR app on the device once after
the runtime is installed or updated. Until then Android keeps the runtime
stopped, and Godot's OpenXR module cannot start (`XR_ERROR_RUNTIME_UNAVAILABLE`
in the log).

The project check flags an Android preset that does not fit. Read the log
with `adb logcat`: the plugin's lines are under Godot's `godot` tag, with the
`DisplayXR:` prefix.

## Project settings

| Setting | Default | Meaning |
|---|---|---|
| `displayxr/window/move_to_display` | on | Move the game window to the 3D display at start, or once the runtime knows where the display is. |
| `displayxr/window/fullscreen_on_display` | on | Make it fullscreen there. |
| `displayxr/rendering/disable_vsync` | on | Turn Godot's vsync off while the session runs (the runtime paces frames). Under Wayland with the 3D image in the game window, vsync is mailbox while the session runs, whatever this says (the runtime's surface covers Godot's, which then gets no frame callbacks); the game's own mode comes back once the 3D image no longer covers the window. |
| `displayxr/window/per_monitor_dpi_aware` | on | Make the game per-monitor DPI aware at start, so the window lands on the 3D display at the right size on mixed-DPI desktops. |
| `displayxr/rendering/mode_switch_seconds` | 0.18 | How long the stereo eases in or out on a 2D/3D switch. |
| `displayxr/rendering/keep_2d_size` | on | On the plugin's own session, keep the main viewport at the window size in every display mode, so Controls keep their size (see [2D units](#2d-units)). Costs video memory: about 760 MiB more on an 8K display; turn it off on a GPU with little memory. |
| `displayxr/input/hand_tracking` | on | Hand tracking on the plugin's own session (see [Hands and controllers](#hands-and-controllers)). |
| `displayxr/input/controllers` | on | Controllers and the stylus on the plugin's own session. |
| `displayxr/cursor_depth/enabled` | off | Start with the [depth-aware cursor](#depth-aware-cursor) on. |
| `displayxr/cursor_depth/source` | Auto | Auto, Measured or Physics. |
| `displayxr/cursor_depth/margin` | 0 | How far in front of the content the cursor floats, in eye baselines; 0 = the runtime's default. |
| `displayxr/cursor_depth/hide_os_cursor` | on | Hide the OS cursor while the runtime draws the depth cursor. |
| `displayxr/cursor_depth/collision_mask` | all | 3D physics layers the Physics source tests. |

The app manifest settings are under [Exporting for the DisplayXR shell](#exporting-for-the-displayxr-shell).

## Sample project

`project/` is a small scene with objects in front of, at, and behind the
convergence plane. Open it in Godot 4.8 and run it. `icon.png` (the project
icon) and `icon_3d.png` (left and right views side by side) are pictures of
the scene; a Windows export writes them as the app's icons for the DisplayXR
shell.

| Key | Action |
|---|---|
| V | Switch the display between 2D and 3D |
| R | Switch between the camera rig and the display rig |
| T | Switch eye tracking between managed and manual |
| W A S D / Q E | Move the camera |
| Up / Down | Convergence distance |
| F1 | Print the display info and the viewer position |
| F2 | Capture the atlas to `Pictures/DisplayXR` |
| U | Show or hide a panel with a button over the 3D views (`DisplayXRWindowUI`) |
| C | Depth-aware cursor on / off |
| Z | Display zone on / off (the middle of the window) |
| L | A flat 2D note in the bottom right corner (`DisplayXRLocal2D`) on / off |
| H | Print the hand and controller trackers |
| Esc | Quit |
| Mouse | Hovering highlights an object; a click prints its name |

`tests/` has the scenes the checks run: `smoke_test.tscn` (2D/3D switching,
both rigs, atlas capture, the window UI, a click through stereo picking),
`features_test.tscn` (depth cursor, display zone, Local2D) and
`auto_convergence_test.tscn` (the sample with `DisplayXRAutoConvergence`; keys
M, X, J, B, see the script). The first two quit with exit code 0 when every
check passes.

## Running without a 3D display

The runtime's simulated display shows the two views side by side in the window:

```bat
set DXR_PLUGIN_EXCLUSIVE=sim-display
set SIM_DISPLAY_OUTPUT=sbs
Godot_v4.8-stable_win64_console.exe --path project
```

`project/tests/smoke_test.tscn` runs the sample, switches between 2D and 3D a
few times, and checks that the render target follows. Along the way it reads
the eye positions, requests an eye tracking mode, captures the atlas, checks
the eased switch and `call_when_running()`, clicks a physics body through
stereo picking, switches to the display rig and back, and draws a quad with
the stereo image shader. At the end it stops DisplayXR, starts it again, and
checks that the 3D eases in.
Exit code 0 = pass, 1 = a check failed, 2 = DisplayXR did not start:

```bat
Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
```

`project/tests/features_test.tscn` checks a `DisplayXRLocal2D` layer, a display
zone (render size, stereo picking inside it) and the depth cursor (physics
source over a body in front of the glass; it moves the mouse to the window
centre). Same exit codes:

```bat
Godot_v4.8-stable_win64_console.exe --path project res://tests/features_test.tscn
```

The plugin logs to Godot's output with a `DisplayXR:` prefix.

## Limitations

- Windows is the tested platform. Linux, macOS and Android build (OpenXR
  module path) but are not tried on a 3D display yet. On Linux (X11 and
  Wayland) and on macOS the 3D image shows in the game window; on Android the
  runtime opens its own view.
- On Android the runtime's own view covers the screen, and touches still reach
  the game. Split-screen and freeform windows need
  `XR_DXR_android_surface_binding` (a view of the game's own), which the
  plugin does not chain yet: the runtime's view cannot go into such a window,
  and the app crashes there. Android 12 and later can put any app in
  split-screen on a tablet, whatever the app declares.
- Godot's default display driver runs a game on X11 (XWayland) when the
  desktop offers both. A game runs on Wayland with `--display-driver wayland`,
  with *Display > Display Server > Driver* set to `wayland` for Linux, or
  where there is no X display.
- Under Wayland the 3D image goes into a sub-surface of the game window
  (`XR_DXR_wayland_surface_binding`, spec 2 or later). The plugin finds that
  window with a Vulkan layer of its own, which it sets for Godot's Vulkan
  instance once the OpenXR instance is made: through `VK_ADD_LAYER_PATH`, or
  on a Vulkan loader older than 1.3.207 through `VK_LAYER_PATH` followed by
  the loader's own folders (in front of a `VK_LAYER_PATH` already set). Its
  manifest is in a folder under `$XDG_RUNTIME_DIR` (or `/tmp`), removed when
  the session is created or the game quits. Not in the editor's Game tab,
  where the game window sits inside the editor's: the runtime opens its own
  window there.
- A Wayland window cannot place itself. With `displayxr/window/move_to_display`
  on (the default), the plugin asks the runtime's
  `window-geometry@displayxr.org` GNOME Shell extension to move it to the 3D
  display. Without the extension, or with two monitors of the 3D display's
  pixel size, you move it yourself (in GNOME, Super+Shift+an arrow key). With
  `displayxr/window/fullscreen_on_display` on (the default), it goes
  fullscreen once it is there, and stays as it is on another monitor (and
  with two monitors of that size: which one is the 3D display is not clear).
  For
  a window that is not fullscreen the runtime needs the window's position on
  the panel, which under GNOME comes from the runtime's
  `window-geometry@displayxr.org` shell extension; without it, play
  fullscreen. `DXR_GODOT_NO_WAYLAND_WEAVE=1` turns the sub-surface off, and
  the runtime opens its own window as before (the game window then stays as
  it is).
- Where the runtime opens its own window (Android, and Wayland with the
  sub-surface off or a runtime without the extension), the display zone, the
  depth cursor and, under Wayland, Local2D layers are placed in the game
  window's pixels, not in that window's, and the render target is not fitted
  to it. Under Wayland, keys typed while the runtime's window has the focus go
  to the runtime (its keyboard device switches 2D/3D, for one), not to the
  game: keep the game window focused. On X11 (`--display-driver x11`, XWayland in a
  Wayland desktop) the 3D image goes into the game window.
- On Linux the runtime offers Vulkan only (no `XR_KHR_opengl_enable`): with
  the Compatibility renderer DisplayXR does not start and the game runs in 2D.
  Use Forward+ or Mobile. The released Linux library needs glibc 2.34 or later
  (Ubuntu 22.04, Debian 12).
- On the OpenXR module path Godot renders both views in 2D too (the runtime
  shows the first). The plugin's own session renders one.
- On the OpenXR module path, after `uninitialize()` Godot's own OpenXR session
  goes on with no XR viewport, and Godot logs `OpenXR: No viewport was marked
  with use_xr, there is no rendered output!` every frame until DisplayXR
  starts again. The game's picture is right. For 2D for a while, use
  `request_display_mode(false)` instead: DisplayXR keeps running, with no
  such line.
- Stereo (two views). Multi-view modes beyond two views are not used.
- Godot 4.8's FSR 1 and MetalFX spatial scaling and its SMAA write each view
  to the render target's own texture, not to the XR image, so stereo views
  come out black or cropped. The XR image is a texture array in 2D too, which
  FSR 1 does not take. While DisplayXR renders the main viewport the plugin
  renders with bilinear scaling and FXAA in their place (it logs this once,
  and `get_display_info().render_3d` shows it). The root viewport's
  properties keep the game's settings, which render again when DisplayXR
  stops.
- A plain 2D `CanvasLayer` is not shown while 3D runs; put UI in the 3D
  scene, or use `DisplayXRWindowUI` / `DisplayXRLocal2D`. The project check
  flags them in the main scene, and the log lists the visible ones at the
  first stereo frame.
- After the runtime stops the plugin's own session for over 3 s (a screen
  lock, another app taking the display), the game continues in 2D until the
  window gets the focus back (`restart_on_focus`). If the runtime frees the
  display while the game window keeps the focus, call `start()` on the rig.
  On Godot's OpenXR module Godot runs the session: a lost session does not
  start again.
- Godot's fullscreen window has no minimize box, so on Windows neither a
  click on its taskbar button nor Win+Down minimizes it (the same without the
  plugin). A game can minimize it with
  `DisplayServer.window_set_mode(DisplayServer.WINDOW_MODE_MINIMIZED)`, for
  example on a key.
- One display zone (one XR viewport). The depth cursor has no scene-depth
  source (Unity's Depth): Godot offers no stall-free depth readback to an
  extension; use Measured, Physics or your own hit point.
- No 3D preview in the editor's 3D viewport (the gizmos show the rig). Run
  the project to see 3D; a game run from the editor shows 3D in the editor's
  Game tab while that tab is on the 3D display (the window is not moved
  there). On macOS the runtime shows that game in a window of its own; run it
  in a floating window without the toolbar (the Game tab's toolbar) to see it
  in the game window.
- The manifest is written for Windows exports only.
- Godot's separate render thread mode is not supported: with it (the project
  setting or `--render-thread separate`) DisplayXR does not start and the game
  runs in 2D. Use the default (Safe).
- Godot and the runtime must render on the same GPU. On a machine with
  several GPUs the plugin's own session asks the runtime for Godot's GPU
  (`DXR_D3D_FORCE_GPU`, unless it is already set), which overrides the Target
  GPU chosen for the game in the DisplayXR Dashboard; if the runtime still uses
  another one, the game runs in 2D. Choose Godot's GPU with `--gpu-index` or
  in Windows' graphics settings, or set `DXR_D3D_FORCE_GPU` (`scanout`,
  `igpu`, `dgpu` or an adapter index) yourself.
- Hand tracking and controllers: on the OpenXR module path Godot's own OpenXR
  input runs and its hand joints are not in the rig frame (see
  [Hands and controllers](#hands-and-controllers)).

## Related repositories

- [displayxr-runtime](https://github.com/DisplayXR/displayxr-runtime): the OpenXR runtime
- [displayxr-unity](https://github.com/DisplayXR/displayxr-unity): Unity plugin
- [displayxr-unreal](https://github.com/DisplayXR/displayxr-unreal): Unreal plugin

## License

Apache-2.0. See [LICENSE](LICENSE).
