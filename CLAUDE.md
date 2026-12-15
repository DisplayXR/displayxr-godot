# displayxr-godot

GDExtension that renders Godot 4.8+ scenes on DisplayXR 3D displays. Two
paths: on Godot's OpenXR module (`xr/openxr/enabled` on; any renderer;
`src/displayxr_openxr.*`) or the plugin's own session (Windows, D3D12). Read
`docs/Architecture.md` before changing the frame loop, the swapchain or the
window code.

## Build

```bat
python -m SCons target=template_debug
python -m SCons target=template_release
```

Needs VS 2022 (C++), Python 3 + SCons. `godot-cpp` is a submodule at
`10.0.0-stable`, built against `api/extension_api-4-8.json` (Godot 4.8's
`--dump-extension-api`). Output: `project/addons/displayxr/bin/`.

## Run and test

```bat
:: sample on the active runtime
Godot_v4.8-stable_win64_console.exe --path project
:: without a 3D display: the runtime's simulated display, side by side
set DXR_PLUGIN_EXCLUSIVE=sim-display
set SIM_DISPLAY_OUTPUT=sbs
:: 2D/3D switch smoke test, exit code 0 = pass
Godot_v4.8-stable_win64_console.exe --path project res://tests/smoke_test.tscn
```

The sample's `project.godot` picks the path (`[xr] openxr/enabled`);
`--xr-mode on` turns the OpenXR module on for one run. `--xr-mode off` also
turns off Godot's XR (multiview) shaders, so the own session refuses it. On
the OpenXR module path, pick the renderer on the command line:
`--rendering-driver vulkan|d3d12`, or
`--rendering-method gl_compatibility --rendering-driver opengl3`.

The plugin logs with a `DisplayXR:` prefix; the runtime's own log lines go to
the same console.

## Rules

- Include `dxr_d3d12.h` (Windows / D3D12 headers) after every godot-cpp header
  in a `.cpp`, never in a header: `windows.h` macros break godot-cpp headers.
  Other Windows headers may follow it.
- Godot 4.8 asks the interface for views through `_get_camera_offsets` /
  `_get_camera_projections`, and only while a tracker of the camera's name
  exists (`head` on the own session, `/displayxr/rig` on the OpenXR module).
- The OpenXR wrapper is registered at the CORE level; Godot frees it. At
  session creation an extension cannot reach the DisplayServer singleton yet.
- The session always runs `PRIMARY_STEREO` and submits exactly two views.
- Editor-only code (export plugin, gizmos, menus, project check) lives in
  `displayxr_editor*.*` and is registered at the EDITOR level, so it never
  runs in an exported game.
- Script-facing methods read through `active_session()` / `active_views()` so
  they behave the same on both paths.
- No per-frame allocations or `ProjectSettings` lookups in `_process`,
  `_get_camera_*` or the wrapper's frame hooks.
- `src/thirdparty/openxr/XR_DXR_*.h` are verbatim copies from
  DisplayXR/displayxr-extensions (`include/openxr/`) at the SHA in
  `.displayxr-extensions-abi`; the `abi-guard` CI job checks them. Refresh
  them from there and bump the SHA together.
- Commit messages and docs in English.
