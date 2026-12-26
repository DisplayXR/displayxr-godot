# Quick start

From an empty Godot project to a scene in 3D on a DisplayXR display. The
[README](../README.md) has the details behind each step.

## 1. Install the runtime

Install the DisplayXR runtime and make it the active OpenXR runtime (see
[displayxr-runtime](https://github.com/DisplayXR/displayxr-runtime)). Without
a 3D display, the runtime's simulated display works too: see
[Run without a 3D display](#run-without-a-3d-display).

## 2. Add the plugin

1. Download `displayxr-godot-<version>.zip` from the
   [Releases](https://github.com/DisplayXR/displayxr-godot/releases) page.
2. Unzip it into the project's folder, so the plugin lands in
   `addons/displayxr/`.
3. Restart the editor so it loads the extension.

## 3. Turn on XR

In **Project > Project Settings** (turn on *Advanced Settings*):

- *XR > Shaders > Enabled*: on.
- *XR > OpenXR > Enabled*: on. Godot's OpenXR module then runs the session,
  on any renderer (Forward+, Mobile, or Compatibility except on macOS).

Restart the editor when it asks.

## 4. Add a rig

Open a 3D scene and use the **DisplayXR** menu in the 3D editor's toolbar:
**Add Camera-Centric Rig** (a game camera the eyes move around) or **Add
Display-Centric Rig** (the node is a window into the scene). The same items
are in the Scene dock's right-click menu. Either adds an `XROrigin3D` with
the rig node under it:

```
Main (Node3D)
└── XROrigin3D
    └── DisplayXRCamera
```

Place the rig node like a camera, looking at your scene.

## 5. Check and run

1. **Project > Tools > DisplayXR Project Check** lists settings that keep 3D
   from showing, each with a fix button.
2. Run the project (F5). The game window moves to the 3D display, goes
   fullscreen and shows the scene in 3D.

A game run from the editor shows inside the editor's **Game** tab when that
tab embeds the game: it shows 3D while the tab is on the 3D display, and the
window is not moved. To run the game in its own window, pick the Game tab's
toolbar button *Run the game in a floating window without the toolbar on the
next run*. On macOS the embedded game has no window of its own, so the
runtime shows the 3D image in a separate window; use the same button to see
it in the game window.

## 6. Add UI

Godot draws no 2D into the two eye views, so a plain `CanvasLayer` is not
shown while 3D runs. Put UI in a `DisplayXRWindowUI` (a `CanvasLayer` drawn
over the 3D views, at a depth you choose) or a `DisplayXRLocal2D` (shown flat
in a rect of the window). On Android neither is shown yet: put UI into the 3D
scene.

## Run without a 3D display

Set these before starting Godot, to get the two views side by side in a
window:

```bat
set DXR_PLUGIN_EXCLUSIVE=sim-display
set SIM_DISPLAY_OUTPUT=sbs
```

On Linux and macOS: `export DXR_PLUGIN_EXCLUSIVE=sim-display SIM_DISPLAY_OUTPUT=sbs`.

## Where the logs are

- **The plugin**: lines that start with `DisplayXR:`, in the editor's
  **Output** panel, in the console of `Godot_v4.8-stable_win64_console.exe`
  (or a game's console build), and in Godot's log file `user://logs/godot.log`
  (on Windows `%APPDATA%\Godot\app_userdata\<project>\logs\`, unless the
  project sets its own user folder). Warnings and errors also show in the
  editor's **Debugger > Errors** tab.
- **On Android**: `adb logcat`; the plugin's lines are under the `godot` tag.
  Exporting for Android needs a few preset settings; see the README's
  *Exporting for Android*.
- **The runtime**: its own lines go to the same console. On Windows it also
  writes `%LOCALAPPDATA%\DisplayXR\DisplayXR_<exe>.<pid>_<timestamp>.log`
  for each process. `displayxr-cli.exe report --zip <file>` collects the
  newest runtime logs and the runtime's state into one file to attach to a
  bug report.

## Troubleshooting

The first column is the line the plugin logs, or what you see.

| Log line or symptom | Cause | What to do |
|---|---|---|
| `Godot's OpenXR runtime is not DisplayXR (no XR_DXR_view_rig); DisplayXR stays off.` | Another OpenXR runtime is the active one. | Make DisplayXR the active runtime, or point `XR_RUNTIME_JSON` at its manifest for one run. |
| `Godot's OpenXR module is on, but it is not running a DisplayXR session; continuing in 2D.` | Godot's OpenXR module did not start (no runtime, or it refused the renderer). | Read Godot's OpenXR errors above this line. |
| `no active OpenXR runtime is registered (is DisplayXR installed?)` or `runtime not found; continuing in 2D.` | The plugin's own session (XR > OpenXR > Enabled off) found no runtime. | Install the runtime, or set `XR_RUNTIME_JSON`. |
| `DisplayXR does not support the separate render thread yet; set Rendering > Driver > Thread Model to Safe.` | *Rendering > Driver > Thread Model* is *Separate*. | Set it to *Safe*. |
| `the plugin's own session needs ...` | XR > OpenXR > Enabled is off and the renderer or driver does not fit the plugin's own session (Forward+ or Mobile on Direct3D 12, XR shaders on). | Turn on XR > OpenXR > Enabled, or change the setting the line names. |
| `Godot renders on another GPU than the one the runtime uses ...` | On a machine with two GPUs, Godot and the runtime picked different ones. | Run Godot on the runtime's GPU (Windows Settings > System > Display > Graphics, or `--gpu-index`), or set `DXR_D3D_FORCE_GPU`. |
| `the runtime found no 3D panel on the desktop (it reports the main monitor); the window stays where it is.` | The display driver has not found the 3D panel. | Check that the display is connected and on; move the window to it by hand. |
| `not shown while 3D runs (Godot draws no 2D into stereo views): ...` | UI in a plain `CanvasLayer`, or `Control`s on the root canvas. | Move it into a `DisplayXRWindowUI` or `DisplayXRLocal2D`. |
| `window UI layers do not support the ... driver` | `DisplayXRWindowUI` needs Direct3D 12, Vulkan or Metal, or OpenGL on Windows. | Use one of those drivers. |
| The 3D image is stretched or blurred on a desktop with mixed scaling (Windows). | The game is not per-monitor DPI aware. | Keep `displayxr/window/per_monitor_dpi_aware` on. |
| `found no X11 window of this process (Godot may run on Wayland); the runtime opens its own window.` (Linux) | Godot runs on Wayland, where a window cannot be shared with the runtime. | Start the game with `--display-driver x11` to see 3D in the game window. |
| 3D in the editor's 3D viewport | Not supported: the editor shows the rig gizmos only. | Run the project. |
| The first headless run of a project the plugin was just added to (`--headless --import`, `--headless --editor --quit`, a CI export) crashes while Godot quits: exit code 139, or no message after the last log line. | Godot 4.8 loads the plugin during its first scan of the project and then crashes on the way out. The import is complete; the crash also happens with the plugin's initialization turned off. | Run the command again (or run `--import` twice in CI): once the project's `.godot` folder lists the plugin, Godot loads it at startup and quits normally. |
