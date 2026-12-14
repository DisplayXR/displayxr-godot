#!/usr/bin/env python
# DisplayXR Godot plugin build.
#
#   scons                       # editor/debug build  (target=template_debug)
#   scons target=template_release
#
# The library lands in project/addons/displayxr/bin/, which is the addon folder
# you copy into a Godot project.

import os

env = Environment(tools=["default"], PLATFORM="")

# Godot 4.8 changed the XR camera API (get_camera_offsets / get_camera_projections),
# so the bindings are generated from the 4.8 extension API dumped from the editor:
#   Godot_v4.8-stable_win64_console.exe --headless --dump-extension-api
env["custom_api_file"] = File("api/extension_api-4-8.json").abspath

env = SConscript("godot-cpp/SConstruct", {"env": env})

# Windows has both paths: the plugin's own D3D12 session and Godot's OpenXR
# module. Linux, Android and macOS use Godot's OpenXR module only.
if env["platform"] not in ("windows", "linux", "android", "macos"):
    print("DisplayXR Godot plugin: platform '{}' is not supported.".format(env["platform"]))
    Exit(1)

# The plugin version (VERSION; a release tag is v<version>).
with open(File("VERSION").abspath, encoding="utf-8") as version_file:
    plugin_version = version_file.read().strip()

env.Append(CPPPATH=["src/", "src/thirdparty/"])
env.Append(CPPDEFINES=["XR_NO_PROTOTYPES"])
if env["platform"] == "windows":
    env.Append(CPPDEFINES=["WIN32_LEAN_AND_MEAN", "NOMINMAX"])
    env.Append(LIBS=["d3d12", "dxgi", "user32", "advapi32", "shell32", "ole32"])
elif env["platform"] == "linux":
    # libX11 is loaded at run time (dlopen), so the plugin needs no X11 to
    # build or to load.
    env.Append(LIBS=["dl"])

sources = Glob("src/*.cpp")
if env["target"] == "template_release":
    # The editor runs the debug library; exported release games carry no
    # editor code (it is registered at the EDITOR level only).
    sources = [s for s in sources if not os.path.basename(str(s)).startswith("displayxr_editor")]
else:
    # The class reference shown in Godot's help (doc_classes/*.xml).
    sources.append(env.GodotCPPDocData("src/gen/doc_data.gen.cpp", source=Glob("doc_classes/*.xml")))

# Only the plugin's own sources see the version, so a new version does not
# rebuild godot-cpp.
plugin_env = env.Clone()
plugin_env.Append(CPPDEFINES=[("DXR_PLUGIN_VERSION", '\\"{}\\"'.format(plugin_version))])

library = plugin_env.SharedLibrary(
    "project/addons/displayxr/bin/libdisplayxr{}{}".format(env["suffix"], env["SHLIBSUFFIX"]),
    source=sources,
)

Default(library)
