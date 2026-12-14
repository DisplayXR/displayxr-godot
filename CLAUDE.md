# displayxr-godot

GDExtension that renders Godot 4.8+ scenes on DisplayXR 3D displays (Windows,
D3D12). Read `docs/Architecture.md` before changing the frame loop, the
swapchain or the window code.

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

The plugin logs with a `DisplayXR:` prefix; the runtime's own log lines go to
the same console.

## Rules

- Include `dxr_d3d12.h` (Windows / D3D12 headers) last in a `.cpp`, never in a
  header: `windows.h` macros break godot-cpp headers.
- Godot 4.8 asks the interface for views through `_get_camera_offsets` /
  `_get_camera_projections`, and only while a `head` tracker exists.
- The session always runs `PRIMARY_STEREO` and submits exactly two views.
- `src/thirdparty/openxr/XR_DXR_*.h` are verbatim copies from
  DisplayXR/displayxr-extensions (`include/openxr/`) at the SHA in
  `.displayxr-extensions-abi`; the `abi-guard` CI job checks them. Refresh
  them from there and bump the SHA together.
- Commit messages and docs in English.
