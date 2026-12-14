# Architecture

How the Godot plugin talks to the DisplayXR runtime, and why it is built this
way. The design follows the Unreal plugin (direct runtime load, own session,
child window, view rig) and fits it into Godot's `XRInterfaceExtension`.

## Pieces

| File | Role | Unreal counterpart |
|---|---|---|
| `src/dxr_runtime.*` | Finds the active runtime (`XR_RUNTIME_JSON`, else the Khronos registry key), loads its DLL in-process, negotiates the loader interface. | `DisplayXRSession::LoadOpenXRLoader` |
| `src/dxr_session.*` | Instance, system, display info, D3D12 session, events, frame loop, `xrLocateViews` with the view rig, rendering modes. | `DisplayXRSession` |
| `src/dxr_overlay_win32.*` | The child window the runtime presents into. | `DisplayXRCompositor` (child window) |
| `src/dxr_swapchain_d3d12.*` | The runtime's swapchain, its images wrapped as Godot textures. | `DisplayXRCompositor` (swapchain) |
| `src/displayxr_interface.*` | The Godot XR interface: frame timing, render target, camera offsets and projections, script API. | `DisplayXRDevice` |
| `src/displayxr_rig.*` | `DisplayXRCamera` / `DisplayXRDisplay` nodes. | `UDisplayXRCamera` / `UDisplayXRDisplay` |
| `src/thirdparty/openxr/` | OpenXR 1.1.51 and the `XR_DXR_*` headers, copied from displayxr-runtime. | `Native/openxr` |

## Why not Godot's OpenXR module

Godot's OpenXR module goes through the OpenXR loader, owns its own session and
expects a headset. DisplayXR needs the window binding extension, the display
rig math, and mode switching, and the runtime's in-process D3D12 compositor is
only reached when the runtime DLL is loaded directly (Unreal ADR-001). So the
plugin is its own `XRInterfaceExtension` and the OpenXR module stays off.

## Startup

1. The extension registers its classes at the SCENE level. The XR server
   singleton is published later, so the interface is added from the main-loop
   startup callback (before the main scene is ready).
2. The rig node's `_ready()` calls `initialize()` on the interface:
   - check the renderer (RenderingDevice on D3D12);
   - load the runtime, create the instance (`XR_KHR_D3D12_enable`,
     `XR_DXR_win32_window_binding`, `XR_DXR_display_info`, `XR_DXR_view_rig`),
     get the system and the display info;
   - get Godot's `ID3D12Device` and command queue from the RenderingDevice;
   - move the game window to the 3D display and make it fullscreen (settings);
   - create the child window, then the session bound to it;
   - add a `head` tracker (Godot's `XRCamera3D` only asks the interface for
     views while a tracker of its name exists; it never gets a pose);
   - turn off Godot's vsync (`xrWaitFrame` paces the loop);
   - make the interface primary and create the swapchain.
3. The rig node makes itself current and turns on XR for its viewport.

Any failure tears down what was made, and the node renders as a 2D camera.

## Frame

Godot runs the renderer on the main thread (Safe thread model), in this order:

```
XRServer::_process    _process()            poll events, xrWaitFrame, xrLocateViews
scene process         XRCamera3D            reads _get_camera_offsets / _get_camera_projections
draw: pre_render      _pre_render()         xrBeginFrame
      viewport        _pre_draw_viewport()  xrAcquire/WaitSwapchainImage; the image is the color target
                      ...Godot renders both views into the 2-layer image and submits...
      end_frame       _end_frame()          xrReleaseSwapchainImage, xrEndFrame with one projection layer
```

Godot submits its work to the same D3D12 queue the session was created with,
before `_end_frame()`. The runtime's work on that queue runs after Godot's, so
no extra fence is needed (the Unreal plugin needs one only because it renders
on another queue).

## Window

DXGI allows one swapchain per window, and Godot presents its own swapchain to
the game window. So, as in the Unity and Unreal plugins, the runtime presents
into a `WS_CHILD` window that covers the game window's client area:

- it never takes the mouse (`WM_NCHITTEST` returns `HTTRANSPARENT`), so input
  goes to Godot as usual;
- input the runtime posts to it (for example from the DisplayXR shell) is
  passed on to the game window, with mouse positions mapped to its client area;
- Godot's borderless fullscreen makes the window 2 px larger than the monitor;
  when the window covers its monitor, the child covers only the monitor, so
  the runtime weaves exactly the visible pixels.

The child follows the game window's size every frame.

## Swapchain

- One swapchain with two array layers (one per eye), or one layer in a 2D
  mode. Format: `R8G8B8A8_UNORM_SRGB` preferred.
- Each image is wrapped with `RenderingDevice::texture_create_from_extension`
  as a `TEXTURE_TYPE_2D_ARRAY` with a UNORM format. Godot's tonemapper already
  writes sRGB-encoded values, the same as Godot's own OpenXR path. The runtime
  creates its images typeless, so the UNORM view of an sRGB image is valid.
- Size = the child window size × the active mode's view scale (a 2×1 3D mode
  renders each eye at half width and half height). A new size or view count
  takes effect after it has been stable for 3 frames; the old images are
  released only after the queue is idle.

## Views

`xrLocateViews` is called with a rig descriptor chained, and the rig pose is
identity (as in the Unreal plugin). The runtime then returns each eye's pose
relative to the camera (camera rig) or to the display plane (display rig), and
an off-axis fov. Godot's `XRCamera3D` node supplies the rig's place in the
world. OpenXR and Godot share axes (−Z forward, +Y up, metres), so the eye
pose is used as the camera offset as is, and the fov becomes a frustum at
Godot's near and far planes.

| Node | Descriptor | Fields |
|---|---|---|
| `DisplayXRCamera` | `XrCameraRigDXR` | `ipdFactor`, `parallaxFactor`, `convergenceDiopters` = 1 / convergence distance, `verticalFov`, `metersToVirtual` = 1, or 1 / (convergence × nominal viewer distance) with `scale_depth_with_convergence` |
| `DisplayXRDisplay` | `XrDisplayRigDXR` | `virtualDisplayHeight` (0 → the physical height), `ipdFactor`, `parallaxFactor`, `perspectiveFactor` |

The node pushes its values when it starts and again every frame, so the first
frame already uses them.

Until the display driver has identified the panel, the runtime reports a zero
display size and returns its default fov without the rig math. The plugin
reads the display info again about once a second until it is known.

## Display modes

The session always runs `PRIMARY_STEREO` and submits two projection views. In
a one-view (2D) mode the swapchain has one layer and both submitted views use
it. `request_display_mode()` picks the last 3D mode with two or more views (or
the first 2D mode) from `xrEnumerateDisplayRenderingModesDXR`, and sends both
`xrRequestDisplayRenderingModeDXR` and `xrRequestDisplayModeDXR`. The answer
is `XrEventDataRenderingModeChangedDXR` (then the render target follows) or
`XrEventDataDisplayModeRequestDeniedDXR`. A changed mode table (the user
switched the display's 3D kind, or the window moved to another screen) is read
again, and the render target follows.

## Shutdown and loss

- At quit, the shutdown callback ends the session while the rendering server
  still runs: wait for the queue, destroy the swapchain, request exit, end and
  destroy the session, destroy the child window, unload the runtime.
- On session loss the interface tears down at the end of the frame and the
  game continues in 2D (`session_lost` signal).
- `XR_SESSION_STATE_EXITING` from the runtime quits the game.

## Not done yet

- Vulkan (Godot's default driver) on Windows, then Linux, macOS (Metal) and Android.
- Editor preview.
- 2D UI composited into the 3D views (Unreal's UI compositing).
- Hand tracking, controllers, the DisplayXR shell's app manifest on export.
- Godot's separate render thread mode.
