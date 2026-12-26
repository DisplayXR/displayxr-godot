# Architecture

How the Godot plugin talks to the DisplayXR runtime, and why it is built this
way. The plugin has two paths to the runtime:

- **On Godot's OpenXR module** (*XR > OpenXR > Enabled* on). Godot owns the
  instance, the session, the swapchains and the frame loop, on every renderer
  its OpenXR module supports: Forward+ and Mobile on Vulkan or Direct3D 12,
  and Compatibility on OpenGL. An OpenXR extension wrapper adds what DisplayXR
  needs. This is the path for every platform.
- **The plugin's own session** (OpenXR module off; Windows, Direct3D 12). It
  follows the Unreal plugin: direct runtime load, own session, child window,
  view rig, fitted into Godot's `XRInterfaceExtension`.

Both share the rig nodes, the child window, the view rig and display mode
code (`dxr::Session`), and the script API (`DisplayXRInterface`).

## Pieces

| File | Role | Unreal counterpart |
|---|---|---|
| `src/dxr_runtime.*` | Finds the active runtime (`XR_RUNTIME_JSON`, else the Khronos registry key), loads its DLL in-process, negotiates the loader interface. | `DisplayXRSession::LoadOpenXRLoader` |
| `src/dxr_session.*` | Instance, system, display info, D3D12 session, events, frame loop, `xrLocateViews` with the view rig, rendering modes, eye tracking mode, atlas capture. On the OpenXR module path it attaches to Godot's instance and session instead of making its own. | `DisplayXRSession` |
| `src/dxr_views.*` | The located views of one frame: camera offsets, projections, eye positions, tracking edges. | `DisplayXRDevice` (views) |
| `src/dxr_overlay_window.h`, `src/dxr_overlay_win32.cpp`, `src/dxr_overlay_x11.cpp`, `src/dxr_overlay_wayland.cpp`, `src/dxr_overlay_cocoa.mm` | The child window the runtime presents into (Windows, X11, macOS), or under Wayland a sub-surface; none on Android. | `DisplayXRCompositor` (child window) |
| `src/dxr_wayland.h`, `src/dxr_wayland_capture.cpp` | The Vulkan layer that finds the game's Wayland window. | — |
| `src/dxr_swapchain_d3d12.*` | The runtime's swapchain, its images wrapped as Godot textures. | `DisplayXRCompositor` (swapchain) |
| `src/displayxr_interface.*` | The Godot XR interface: frame timing, render target, camera offsets and projections, script API. On the OpenXR module path it is only the script API. | `DisplayXRDevice` |
| `src/displayxr_openxr.*` | The OpenXR extension wrapper for Godot's OpenXR module. | — |
| `src/displayxr_rig.*`, `src/displayxr_rig_picking.cpp` | `DisplayXRCamera` / `DisplayXRDisplay` nodes: the plain camera, the rig pushed each frame, stereo object picking. | `UDisplayXRCamera` / `UDisplayXRDisplay` |
| `src/dxr_stereo_math.*` | One eye's window as a frustum, the cyclopean frustum, screen point to ray and back. | — |
| `src/displayxr_window_ui.*`, `src/displayxr_local_2d.*`, `src/dxr_window_layers.*` | `DisplayXRWindowUI` (window-space layer) and `DisplayXRLocal2D` (Local2D layer, `XR_DXR_local_3d_zone`): a CanvasLayer drawn into a SubViewport, copied into a layer swapchain each frame. | Unreal UI compositing |
| `src/dxr_mode_switch.*` | The eased 2D/3D switch sequence. | Unity: `DisplayXRModeSwitch` |
| `src/displayxr_auto_convergence.*`, `src/dxr_auto_convergence_math.*` | `DisplayXRAutoConvergence`. | Unity: `DisplayXRAutoConvergence` |
| `src/dxr_input.*` | Own session only: hand tracking (`XR_EXT_hand_tracking`, the rig chained on the joint locate) and controllers (the `displayxr_input` action set: `khr/simple_controller`, and the MX Ink stylus with `XR_LOGITECH_mx_ink_stylus_interaction`). | `DisplayXRControllers`, `DisplayXRHandTracking` |
| `src/displayxr_input.*` | Own session only: publishes them as Godot trackers (`left_hand` / `right_hand`, `/user/hand_tracker/left` / `right`), placed by the rig node's transform under its `XROrigin3D`; haptics. | `DisplayXRInputDevice` (DisplayXRInput module) |
| `src/displayxr_editor*.*` | Editor only: the app manifest written (and optionally registered) on export, the rig gizmos, the add-rig menu, the project check. | `DisplayXREditor` module (`DisplayXRManifestSettings`, `DisplayXRRigVisualizers`) |
| `src/dxr_platform.*`, `src/dxr_platform_cocoa.mm` | Process helpers: the command line, the thread model check, the monitor under a desktop point (Windows, macOS), pointing the runtime at Godot's GPU, the pictures folder. | — |
| `src/dxr_settings.*` | Project settings helpers. | — |
| `src/dxr_cursor_depth.*`, `src/dxr_display_zone.*` | The depth cursor's chain and footprint math (`XR_DXR_cursor_depth`), the display zone (`XR_DXR_display_zones`): engine-neutral. | Unity `displayxr_cursor_depth_math.h`, `ps_cursor_chain` |
| `src/displayxr_features.*`, `src/displayxr_interface_features.cpp` | Both on one session path (a `dxr::LocateHook` on `locate_views`): the zone's pixel rect, the pointer, the physics footprint rays, the OS cursor; and their script API on the singleton. | Unity `DisplayXRCursorDepth` |
| `src/thirdparty/openxr/` | OpenXR 1.1.51 and the `XR_DXR_*` headers, copied from displayxr-extensions at the SHA in `.displayxr-extensions-abi`. | `Native/openxr` |

## On Godot's OpenXR module

Through the OpenXR loader the runtime still composites in the app's process
(the IPC path is only for apps the DisplayXR shell launches), so Godot's own
OpenXR session gets the same in-process compositor as the plugin's own
session, on Vulkan, Direct3D 12 and OpenGL alike. `DisplayXROpenXRExtension`
is registered at the CORE level when Godot will start OpenXR: `--xr-mode
on` / `off` on the command line, else *XR > OpenXR > Enabled*. Godot applies
`--xr-mode` only later, so the plugin reads the process command line itself.
(`--xr-mode off` also turns off Godot's XR shaders; the own session then does
not start, see Startup below.)
The extension adds:

| Hook | What it does |
|---|---|
| `_get_requested_extensions` | Asks for `XR_DXR_display_info`, `XR_DXR_view_rig`, the platform's window binding (`XR_DXR_win32_window_binding` on Windows, `XR_DXR_xlib_window_binding` on Linux, and also `XR_DXR_wayland_surface_binding` for a game that is going to run on Wayland, `XR_DXR_cocoa_window_binding` on macOS), `XR_DXR_atlas_capture`, `XR_DXR_cursor_depth`, `XR_DXR_local_3d_zone` and `XR_DXR_display_zones`, all optional. Without `XR_DXR_display_info` and `XR_DXR_view_rig` (another runtime) the wrapper does nothing. |
| `_on_instance_created` | Linux, for a game that is going to run on Wayland: turns the window capture layer on (see Window), after the runtime made its own Vulkan device and before Godot makes its Vulkan instance and its window. |
| `_set_session_create_and_get_next_pointer` | Attaches `dxr::Session` to Godot's instance (reads the display info), creates the child window over the game window, and chains the window binding. The engine's DisplayServer singleton is not reachable from an extension this early, so the game window is found natively: with `EnumWindows` (class `Engine`, this process) on Windows, by `_NET_WM_PID` on X11, as the window whose content view is a `GodotContentView` on macOS. Under Wayland the window comes from the capture layer, and a sub-surface takes the child window's place (see Window). Without a window (no libX11, the capture found nothing) the runtime opens its own. |
| `_on_session_created` | Attaches to the session: a LOCAL space and the mode table. The child window shows only while `DisplayXRInterface` runs on the session (`interface_started()` / `interface_stopped()`): Godot's session goes on after `uninitialize()`, with no XR viewport, and the runtime would keep showing its last 3D frame over the game's own image. After a stop the child hides two frames later (`_on_process()` counts them), once Godot has presented its 2D image: until then the game window holds Godot's OpenXR mirror of the last 3D frame (the left view, stretched or in a corner). After a start on a session that already runs, the game's 2D image stays until the child has a new frame, since it still holds the 3D frame from before the stop: on Windows and X11 the child shows covered until the third new frame (`show_covered()`: an empty window region, an empty bounding shape), elsewhere it stays hidden until the first. A start after Godot's own locate (from a script's `_process()`, say) does not count its frame: Godot submits it with the views it located without the rig. The runtime may still repaint that frame, so the rig's camera gets the right views in it, if it asks after the start (`locate_late()`); if it asked before, Godot only clears the frame. (Shown at the first on X11, the runtime's repaint put the 3D frame from before the stop up for some frames.) Meanwhile Godot presents no mirror into the game window (`hold_game_window()`): it would show around or instead of the child, the left view in a corner and the rest black. |
| `_set_view_locate_info_and_get_next_pointer` | Chains the rig on Godot's own `xrLocateViews`, so the views Godot submits are the rig's; a display zone goes in front of it. |
| `_set_projection_layer_and_get_next_pointer` | The display zone (and its feather) on Godot's projection layer. |
| `_on_process` (after `xrWaitFrame`) | Moves the window to the 3D display when the display's desktop rect is first known or changes (see Window). Every frame: follows the window size, sets the render region (the zone's view size while a zone is active), locates the views for the rig node. That locate also carries the depth cursor's hint, in Godot's play space: the runtime draws the cursor only for a projection layer in the locate's space. |
| `_on_state_stopping` | The runtime draws no cursor without frames: the OS cursor comes back. |
| `_on_event_polled` | Rendering mode and eye tracking events; `DisplayXRInterface` turns mode changes into its signals. |
| `_get_camera_offsets` / `_get_camera_projections` | The rig node's views. |

The rig node is an `XRCamera3D` bound to the tracker `/displayxr/rig`, not
`head`. Godot's OpenXR module gives the `head` tracker the runtime's head pose,
which would move the node; the rig tracker never gets a pose, so the node
stays where the scene puts it, and Godot asks the wrapper for its views (the
OpenXR module hands every tracker but `head` to its wrappers).

**Render size.** Godot sizes its swapchain from the runtime's recommended view
size, which fits the 3D modes. The wrapper raises Godot's render target
multiplier until the swapchain fits the largest view any mode needs for the
window (a 2D view is the whole window), and sets Godot's render region to the
window size times the active mode's view scale. Godot renders and submits only
that region, so a mode switch does not rebuild the swapchain.

**2D.** Godot always renders both views. In a one-view mode the runtime
returns the second view at the first one's pose and shows view 0.

## Rig nodes

Several rig nodes can be in a scene. Each one binds to the rig tracker; Godot
asks for views only for the current camera, and only the current rig node
pushes its rig descriptor each frame, so `make_current()` switches rigs. A rig
node with `auto_start` off attaches itself (tracker, XR on its viewport) once
another node has started DisplayXR. Without DisplayXR the node is a normal
camera: `DisplayXRCamera` at its `vertical_fov`, `DisplayXRDisplay` at the
angle the display fills from the nominal viewer position. The node sets that
projection only when one of its inputs changes. A display rig's plain eye is
off the node (at the nominal viewer), so its projection is an off-axis
`set_frustum()` and the rendering server's camera transform is moved to the
eye; `fov`, `projection`, `size` and `frustum_offset` are hidden in the
inspector because the rig owns them.

### Stereo object picking

Godot's physics picking casts the ray from `Camera3D`'s own projection; in a
stereo XR viewport it warns and turns itself off. While a rig node is current
and renders DisplayXR's views, and its viewport has physics object picking on,
the rig takes picking over (`stereo_object_picking`): it turns the viewport's
picking off (a meta marks that the rig did, so it is turned back on when the
rig lets go), and adds an internal node in front of the viewport's children
that queues the viewport's unhandled mouse events. In the physics frame the
rig casts each event's ray through the cyclopean frustum (from between the
eyes through the window both views share) with `intersect_ray_into`, a reused
query and result, and bodies without `input_ray_pickable` excluded. It then
does what Godot's picking does: `mouse_entered` / `mouse_exited`, a passive
hover check when the mouse rests while the scene moves, `input_event` to the
body a button went down on until it is released, and `_input_event`.

Screen points are in the main viewport's 2D units, as its input events (see
2D units below).

## 2D units

While XR renders the window, Godot sizes the root viewport to the render
target every frame (`Viewport::_check_xr_size`, no 2D override, no stretch):
its visible rect, which Controls anchor to, is in render-target pixels, while
the OS delivers the mouse in window pixels. `DisplayXRInterface` sets the
root's global canvas transform to window / render target each frame
(`update_root_canvas`; the saved transform comes back at teardown), so input
events are turned into the same units and `get_screen_transform()` maps them
to window pixels. It changes drawing nowhere: Godot draws no 2D canvas into a
multiview target, and the one single-view case (the own session in 2D)
renders at the window size, a scale of 1.

The render target is the swapchain on the OpenXR module path, one size for
the session (the render region changes inside it). XRInterfaceExtension has
no render region in 4.8, so on the own session `keep_2d_size` (on by default)
keeps the target at the window size in every mode and renders the 3D scene
at the mode's view size through the root's 3D resolution scale instead
(`update_root_3d`: the game's own scale times view / target, set in the
rendering server only, so the Viewport's properties keep the game's values;
those render again in 2D and at teardown, and a value the game sets
meanwhile is read the next frame). Godot scales the 3D image up into the target and the
runtime scales the target down into the view. For a whole factor (2x on a
two-view side-by-side display) and Godot's default bilinear mode, the plugin
sets nearest scaling: each rendered pixel becomes a 2x2 block, which the
runtime's bilinear downscale at the view's pixel centres returns unchanged,
so the views match a view-sized target pixel for pixel (checked with atlas
captures on the simulated display) for the cost of one upscale pass. With
the setting off the target is the view size and fixed-size Controls change
size with the mode. A display zone keeps the window's render size either way
(the runtime scales the zone's views into the zone), so turning a zone on
does not rescale the UI.
Rects that must stay put on the screen are not kept in these units: the
zone's rect is in window pixels and `DisplayXRLocal2D.rect` in fractions of
the window, and both are turned into the current units each frame.

## Script API and events

`DisplayXRInterface` is the script API on both paths. Scripts get it with
the static `DisplayXRInterface.get_singleton()`: it is not an engine
singleton, because XR interfaces are RefCounted and Godot is phasing out
RefCounted engine singletons. It reads from whichever
`dxr::Session` and `dxr::FrameViews` are active (the wrapper's on the OpenXR
module path, its own otherwise), so every method behaves the same on both.
Eye tracking state and the eyes in display space come from the located views
(`XrViewDisplayRawDXR` chained on the view state); `eye_tracking_changed` fires at the end of the interface's `_process` when it
differs from the last one sent. The runtime's
`XrEventDataEyeTrackingStateChangedDXR` updates the managed / manual mode and
sends the signal at once; the check at the end of `_process` keeps it in step
with the views Godot renders. `capture_atlas()` calls
`xrCaptureAtlasDXR`, which writes the PNG on the runtime's next composited
frame; the default name and the `atlas_saved` signal (sent when the request
is accepted, as the Unity plugin does) follow the Unity plugin.
`call_when_running()` calls at once while the session runs, else once on
`session_started`.

## Editor

`displayxr_editor*.*` is registered at the EDITOR level only, and left out
of release builds, so none of it is in an exported game:

- `DisplayXRExportPlugin` writes `<exe>.displayxr.json` (the DisplayXR app
  manifest, schema 1) and the icons next to a Windows `.exe` export, from the
  *DisplayXR > App Manifest* settings, falling back to the project's name,
  description and icon. Images are converted to PNG; SVG icons are drawn at
  512 px on the short side. With *Register On Export* on it also writes the
  registered manifest (with `exe_path`) and its icons to
  `%LOCALAPPDATA%\DisplayXR\apps\<sanitized name>`, as the Unity plugin's
  build step does, and leaves a file there alone when it points at another
  executable that still exists. Icons are rewritten only when they changed:
  the shell keeps them open.
- `DisplayXRAndroidExportPlugin` serves Android exports with *XR Mode*
  OpenXR, through Godot's Gradle build hooks: the Khronos OpenXR loader as a
  dependency (Godot bundles none on Android), `<queries>` for the DisplayXR
  runtime's packages and its `CONNECT` service in the manifest,
  `com.displayxr.force_ipc` in the application element (the runtime's
  in-process path needs an app that binds its own surface), and, when
  `addons/displayxr/android/` holds a `DisplayXR-Client*.aar`, that library
  with `androidx.startup` (a local library brings no dependencies of its
  own). Godot calls these hooks after `_export_begin`, so the preset's
  options are readable there.
- `DisplayXRGizmoPlugin` draws the convergence plane of `DisplayXRCamera` and
  the virtual display and nominal-viewer frustum of `DisplayXRDisplay`, from
  the same numbers the rig uses (a default display in the editor).
- `DisplayXREditorPlugin` adds the **DisplayXR** menu to the 3D editor's
  toolbar and `DisplayXRSceneMenuPlugin` the same items to the Scene dock's
  right-click menu: add an `XROrigin3D` with a rig node as one undo step.
- `DisplayXRProjectCheck` (`displayxr_editor_check.*`) is the project check
  dialog: rules that only read the project settings, the main scene and the
  export presets, and fixes that set project settings through the editor's
  undo history and save at once. `_export_begin` logs its failing errors.
- Node icons are SVGs in `addons/displayxr/icons/`, named in the
  `.gdextension`'s `[icons]` section; their imports scale with the editor
  and follow the editor theme's colours.

## The plugin's own session

Used when Godot's OpenXR module is off (Windows, Direct3D 12). The runtime DLL
is loaded directly, as in the Unreal plugin (its ADR-001).

### Startup

1. The extension registers its classes at the SCENE level. The XR server
   singleton is published later, so the interface is added from the main-loop
   startup callback (before the main scene is ready).
2. The rig node's `_ready()` calls `initialize()` on the interface:
   - check the renderer (RenderingDevice on D3D12), that Godot compiled
     its XR (multiview) shaders: *XR > Shaders > Enabled*, which
     `--xr-mode off` overrides, and that Godot renders on the main thread
     (thread model Safe, including a `--render-thread` override and the
     setting's feature overrides);
   - get Godot's `ID3D12Device` and command queue from the RenderingDevice;
   - on a machine with several GPUs, point the runtime at Godot's adapter
     (`DXR_D3D_FORCE_GPU=<DXGI adapter index>`, unless already set), before
     the runtime DLL loads: the runtime reads it with `getenv()` at the
     graphics requirements call;
   - load the runtime, create the instance (`XR_KHR_D3D12_enable`,
     `XR_DXR_win32_window_binding`, `XR_DXR_display_info`, `XR_DXR_view_rig`
     spec 2 or later), get the system and the display info;
   - if the runtime's adapter is not Godot's, stop here: the image would
     cross adapters and present black (as in the Unity plugin);
   - move the game window to the 3D display and make it fullscreen (settings,
     see Window);
   - create the child window, then the session bound to it (over a game that
     already shows, the child stays covered until the second frame is
     submitted: it is empty until the runtime presents);
   - add a `head` tracker (Godot's `XRCamera3D` only asks the interface for
     views while a tracker of its name exists; it never gets a pose);
   - hands and controllers (`displayxr/input/*` settings): their optional
     extensions go into the instance; after the session, the action set,
     its suggested bindings, the attach, the action spaces, one hand tracker
     per hand when the system reports a hand tracking source, and the Godot
     trackers;
   - turn off Godot's vsync (`xrWaitFrame` paces the loop);
   - make the interface primary and create the swapchain.
3. The rig node makes itself current and turns on XR for its viewport (and
   turns it off again if DisplayXR stops, also in a `SubViewport`). A
   `SubViewportContainer` cannot draw an XR `SubViewport` (its texture has a
   layer per view), so while DisplayXR runs the rig hides the container's
   canvas item in the rendering server only; the node stays visible and the
   `SubViewport` keeps rendering.

Any failure tears down what was made, and the node renders as a 2D camera.
Once the session runs (`READY`, `xrBeginSession`), Godot's vsync is off:
`xrWaitFrame` paces the loop.

### Frame

Godot runs the renderer on the main thread (Safe thread model), in this order:

```
XRServer::_process    _process()            poll events, xrWaitFrame, xrLocateViews,
                                            xrLocateHandJointsEXT (same rig), xrSyncActions,
                                            action poses; publishes the trackers
scene process         rig node              pushes its rig values and its transform under
                                            its XROrigin3D (trackers placed again if it moved)
                      XRCamera3D            reads _get_camera_offsets / _get_camera_projections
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

On X11 (desktop Linux, OpenXR module path) the same holds for the same
reason: two presenters on one window show nothing. The plugin loads libX11 at
run time (so it builds and loads without X11), opens its own Xlib connection,
finds Godot's window by `_NET_WM_PID` (the largest window of this process, a
few levels below the root, as a window manager frame or the editor's Game tab
nests it; Godot's game window, WM_CLASS `Godot_Engine`, wins over another
window with the same PID, as can happen in a PID namespace), and binds a child
window with `XR_DXR_xlib_window_binding`. The child selects no events, so X
delivers the mouse and the keyboard to Godot's window; it moves and clips with
its parent, so only its size is followed (`XGetGeometry` each frame). Godot
selects `SubstructureRedirect` on its window and answers no map or configure
requests, so the child is override-redirect, or it would never be mapped or
resized. Godot also takes the child's `ConfigureNotify` (through
`SubstructureNotify`) as its own window's size; the child always has that
size, so this changes nothing once the child has caught up. The child has no
background and is mapped only while DisplayXR runs on the session, so a
session that fails or ends leaves the game's own image visible. At a start it
is mapped with an empty shape (libXext, `show_covered()`) until the runtime
has presented new frames into it. The connection stays open for the life of the process, as
the runtime derives its XCB connection from it. X errors on that connection (a
window already gone at shutdown) are caught around each call instead of
reaching Godot's process-wide handler.

Under Wayland (desktop Linux) the runtime weaves into a sub-surface of the
game window, through `XR_DXR_wayland_surface_binding` (spec 2 or later, for
the surface's size), as in the Unity plugin:

- **Finding the window** (`dxr_wayland_capture.cpp`). Godot's `wl_display` and
  `wl_surface` are not reachable when the session is created, so a Vulkan
  layer, which is the plugin's own library, records them when Godot makes its
  Vulkan surface, and the size of each swapchain Godot makes on it. The layer
  is turned on through the environment in `_on_instance_created()` and off
  again when the window is found, at the latest when the session is created,
  so only Godot's own Vulkan instance carries it. `dxr_wayland.h` has the
  details. It is off on X11, in the editor's Game tab, without the binding,
  and with `DXR_GODOT_NO_WAYLAND_WEAVE=1`; the runtime then opens its own
  window.
- **The sub-surface** (`dxr_overlay_wayland.cpp`) sits above the game window's
  surface, is desynchronised and takes no input. It lives on Godot's own
  connection, on an event queue of its own that only the main thread
  dispatches. Its buffer has the size of Godot's (device pixels), and a
  `wp_viewport` maps it onto the window's logical size, so the weave is 1:1
  with the panel. `xrSetWaylandSurfaceGeometryDXR` tells the runtime a new
  size and the refresh of the monitor the window is on.
- **Hiding.** Mutter sends no frame callbacks to a surface that is unmapped or
  fully covered, and a runtime that presents in FIFO mode would then wait and
  hold up Godot. So a hidden sub-surface stays mapped, above the game, with a
  viewport of one pixel, which applies at the runtime's next present (the
  plugin commits it for a runtime that presents nothing). The runtime cannot
  see that the sub-surface is hidden, so the plugin turns the lens off and on
  with it (`set_wayland_lens()`), and off after `xrBeginSession` while it is
  hidden. After a lost session whose runtime no longer presents, it is
  unmapped one second after the hide (`check_wayland_hide()`); after a
  destroyed session it is destroyed (`drop_wayland_weave()`).
- **V-Sync.** While the sub-surface covers the window, Godot's own surface
  gets no frame callbacks either: `set_vsync_for_session()` sets Godot's
  V-Sync to mailbox for the session, and the game's mode comes back once the
  window is uncovered. Without callbacks `DisplayServer.window_can_draw()` is
  false after a second, so the plugin does not take that for a minimized
  window there (`is_game_window_minimized()`).
- **Known risk.** The hidden pixel is at the window's top-left. While
  DisplayXR is stopped, a window over that corner, or the corner outside the
  screens, stops its frame callbacks too: a runtime whose driver waits for
  them would hold up the game.

On macOS the child is an `NSView` with its own `CAMetalLayer` (set before
`wantsLayer`, so the runtime takes the layer as it is), added over the content
view of Godot's window, as in the Unity plugin, and bound with
`XR_DXR_cocoa_window_binding`. Godot keeps presenting into its content view's
layer underneath. `hitTest:` returns nil, so the mouse goes to Godot's view;
the view never becomes first responder, so the keyboard stays with Godot. It
follows the content view through its autoresizing mask, and the render region
is its bounds in backing (physical) pixels. The runtime takes a window's drag
and resize over only when the bound view is the window's content view
(`XR_DXR_cocoa_window_binding` spec 8; older runtimes never do), so AppKit
keeps them here. AppKit is used on the main
thread only. Window UI layers use `XR_KHR_metal_enable` swapchain images on
Godot's Metal driver.

The game window is moved to the 3D display whenever the display's desktop
rect is first known or changes, so display info that arrives late (the
driver identifies the panel after the session starts) still moves it. The
runtime's rect is in physical pixels, and Godot's screen positions are only
physical when the process became per-monitor DPI aware, so the monitor is
found natively in a per-monitor-aware thread scope and handed to Godot by
screen index; Godot then moves the window and makes it fullscreen. An
all-zero rect (display_info spec 18 or later) means unknown and moves
nothing; the origin-only struct is used only from an older runtime, where
(0, 0) can also mean unknown. A rect the runtime did not confirm as a 3D
panel moves nothing either. A game run from the editor sits in the
editor's Game tab (Godot starts it with `--wid`): it is not moved, and shows
3D while that tab is on the 3D display. On macOS the Game tab also passes
`--embedded`: the game draws into a layer the editor shows and has no window,
so no view is bound and the runtime opens its own window. On X11 Godot's screen positions are
the desktop's physical pixels, so the screen is found by Godot's own screen
rects. Under Wayland a window cannot place itself: with the 3D image in the
game window, the runtime's GNOME Shell extension
(`window-geometry@displayxr.org`) is asked to move it to the panel's top-left
(`dxr_wayland_move.cpp`: a D-Bus call on a thread of its own, libdbus loaded
at run time), and where that fails the log says how to move it by hand. The
panel is the one Godot screen of its pixel size: the runtime's rect is in
X11's coordinates, not the compositor's. The window
goes fullscreen once it is there (the sub-surface is on one output, of the
panel's pixel size, and has the window's size by then). With two monitors of
that size it stays as it is. It does not go fullscreen on another monitor: that one
may have another shape, and the runtime, which learns of the window's new size
from the compositor before its own swapchain has it, then draws outside its
image and the GPU device is lost.
On macOS the runtime's rect is in CoreGraphics points from the main display's
top-left, while Godot's screen positions are scaled and start at the top-left
of all screens, so the screen is the `NSScreen` whose `CGDisplayBounds` holds
the rect's centre; Godot counts screens in `[NSScreen screens]` order.

## Swapchain (own session)

- One swapchain with two array layers (one per eye), or one layer in a 2D
  mode. Format: `R8G8B8A8_UNORM_SRGB` preferred. A runtime that offers only
  UNORM formats gets a warning: the sRGB-encoded image would be read as
  linear.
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
| `DisplayXRCamera` | `XrCameraRigDXR` | `ipdFactor`, `parallaxFactor`, `convergenceDiopters` = 1 / convergence distance, `verticalFov`, `metersToVirtual` = 1, or 1 / (convergence × nominal viewer distance) with `scale_depth_with_convergence` (view_rig spec 3; an older runtime ignores the field, so the option is ignored there with a one-time warning) |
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

**Eased switch.** `request_display_mode()` runs the sequence the Unity plugin
uses (`dxr::ModeSwitch`): the hardware request goes out at once. From 3D to
2D the rig's `ipd_factor` is scaled down to 0 over `mode_switch_seconds`
(smoothstep), and only then is the rendering mode requested, so 2D starts on
a picture that is already flat. From 2D to 3D the rendering mode is requested
first and the scale then rises to 1. A switch can turn back mid-way; a 3D to
2D switch that has not reached its request never changes the rendering mode. A 3D mode the app
did not ask for (the display's own button) brings the scale back up.

A start over the game's 2D picture (`begin_flat_start()`: a stop and a start,
a restart at the focus, a start from a script) begins at scale 0 and eases in
the same way, 0.3 s after the second frame with views, as after a restore from
minimized. At the launch there is no picture yet, and 3D starts at once.

**Showing and hiding the child on Windows.** The runtime drops the lens and
stops presenting while nobody can see its window. It checks that on the window
events of top-level windows, and otherwise twice a second. A child window's
show or hide is not one of them, so the plugin raises the event for the
child's top-level window (`announce_child()`); without it the lens and the
picture follow up to 0.5 s late.

## Window UI

`DisplayXRWindowUI` is a `CanvasLayer`. Godot draws no 2D canvas into a
multiview viewport, so while DisplayXR runs the node points its canvas at an
internal `SubViewport` (`CanvasLayer.custom_viewport`) of the window's size
times `resolution_scale`. The node stays in the main viewport, so its
Controls get input as in any `CanvasLayer`. Once a frame, in a post-draw hook,
`dxr::WindowLayers` copies each layer's viewport texture into a one-image
OpenXR swapchain of the same size (made with plain OpenXR calls on the active
session; a RenderingDevice copy on D3D12 and Vulkan, a framebuffer blit on
Compatibility, which flips a Local2D layer's rows: the runtime reads an OpenGL
Local2D image bottom row first, as OpenXR has it, and a window-space one top
row first) and submits it as an `XrCompositionLayerWindowSpaceDXR` over the
projection layer, across the whole window at the node's disparity. The copy
runs at the main viewport's post-draw while it draws XR: Godot draws it after
every SubViewport, so the layers show this frame's UI. With the rig in a
SubViewport and the main viewport not on XR, it runs at the first XR
viewport's, and a layer's SubViewport that Godot draws after that one shows a
frame late. Layers go bottom first by canvas layer. The own session appends them to its
`xrEndFrame`; on the OpenXR module path the wrapper is a composition layer
provider. A new window size is applied after 3 stable frames.

The SubViewport shows the main viewport's visible rect (its 2D units),
stretched to its pixels. `DisplayXRLocal2D` does the same for the part of the
canvas over its rect only, a SubViewport of the rect's window pixels, and
submits an `XrCompositionLayerLocal2DDXR` there: the runtime composites it
after the weave, flat, and a display that can switch part of its lens is 2D
under it. Local2D layers go under
the window-space layers. They need `XR_DXR_local_3d_zone` spec 4 or later
(spec 4 moved its structure type values); without it a `DisplayXRLocal2D` is
submitted as a window-space layer over the whole window, at disparity 0, so
what it draws stays visible where its Controls take input. A display zone's
feather needs `XR_DXR_display_zones` spec 3 and is left out before that.

## Shutdown and loss

- At quit, the shutdown callback ends the session while the rendering server
  still runs: wait for the queue, destroy the swapchain, request exit, end and
  destroy the session, destroy the child window.
- The runtime DLL is never unloaded, also not on a fall back to 2D: its
  in-process compositor can leave threads and window subclasses behind. A
  later start reuses it.
- On session loss the interface tears down at the end of the frame and the
  game continues in 2D (`session_lost` signal). A loss that a frame call
  returns (`xrWaitFrame` / `xrBeginFrame` / `xrEndFrame`) is reported by the
  next event poll, so it ends the same way.
- After `STOPPING` the session is ended and vsync comes back. The runtime
  normally answers with `READY` (the session begins again) or `EXITING`; a
  session still stopped after 3 seconds falls back to 2D, so the child window
  does not stay over a game that renders nothing.
- After either fall back on the plugin's own session the interface notes it
  (`did_session_fall_back()`), and the rig node that was current calls
  `start()` at the next `NOTIFICATION_APPLICATION_FOCUS_IN`
  (`restart_on_focus`). A start that fails waits for the focus after that.
  `uninitialize()` from the game clears the note.
- `XR_SESSION_STATE_EXITING` from the runtime quits the game.

## Not done yet

- Linux, macOS and Android builds exist (Godot's OpenXR module path) but are
  not tried on a 3D display yet. On X11, Wayland and macOS the runtime
  presents into the game window; on Android it opens its own view (the
  Android surface binding is not chained yet). That view is full-screen only:
  split-screen and freeform windows need the surface binding, which takes a
  view of the game's own over Godot's (Java), and the runtime's in-process
  path, whose display processor the game's manifest must then be able to see.
- A 3D preview in the editor's 3D viewport; the gizmos show the rig only. (A
  game run from the editor does show 3D in the editor's Game tab, while that
  tab is on the 3D display; on macOS the runtime shows it in a window of its
  own.)
- On the OpenXR module path, Godot's hand joints are located without the rig
  (Godot offers no hook on `XrHandJointsLocateInfoEXT`), so they are not in the
  rig frame; controller poses are.
- Hands and controllers on the own session: the bound profile is polled (every
  15 frames) rather than read on `XrEventDataInteractionProfileChanged`; with
  `XR_DXR_view_rig` older than spec 4 the joints stay in LOCAL metres (no
  display-plane fallback as in the Unreal plugin).
- More than one display zone (each needs its own projection layer, so its own
  viewport and rig), and the depth cursor's scene-depth source.
- The app manifest for Linux exports, and registering the app with the shell
  at install time.
- Godot's separate render thread mode (DisplayXR refuses to start and the game
  runs in 2D).
