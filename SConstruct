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

# macOS: the oldest macOS Godot 4.8 runs on (its Intel build targets 11.0, its
# Apple silicon build 13.0), unless given on the command line (the compiler's
# default is the build machine's own version). Also LSMinimumSystemVersion in
# the framework's Info.plist below.
MACOS_MINIMUM = "11.0"
ARGUMENTS.setdefault("macos_deployment_target", MACOS_MINIMUM)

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
    env.Append(LIBS=["d3d12", "dxgi", "user32", "gdi32", "advapi32", "shell32", "ole32"])
elif env["platform"] == "linux":
    # libX11 is loaded at run time (dlopen), so the plugin needs no X11 to
    # build or to load.
    env.Append(LIBS=["dl"])
    # Export the entry points only. The library carries its own libstdc++
    # (use_static_cpp), whose locale ids are "unique" symbols: glibc shares
    # those between all libraries in the process, RTLD_LOCAL or not. Exported,
    # they mixed up the system's libstdc++, which arrives with the runtime,
    # and the game crashed at the first number a library wrote to a C++
    # stream. nodelete: glibc also kept the library loaded for them, and it
    # stays so.
    env.Append(LINKFLAGS=["-Wl,--version-script=" + File("src/linux_exports.map").abspath, "-Wl,-z,nodelete"])
elif env["platform"] == "macos":
    # The child view (dxr_overlay_cocoa.mm), built without ARC.
    # CoreGraphics for the screen lookup (dxr_platform_cocoa.mm), Metal for
    # the GPU wait before window layer swapchains go (dxr_gpu_wait_metal.mm).
    env.Append(LINKFLAGS=["-framework", "AppKit", "-framework", "QuartzCore", "-framework", "CoreGraphics", "-framework", "Metal"])

sources = Glob("src/*.cpp")
if env["platform"] == "macos":
    sources += Glob("src/*.mm")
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

if env["platform"] == "macos":
    # A framework, which Godot loads on macOS and an export signs:
    # <name>.framework/<name> and Resources/Info.plist.
    name = "libdisplayxr{}".format(env["suffix"])
    framework = "project/addons/displayxr/bin/{}.framework".format(name)
    library = plugin_env.SharedLibrary("{}/{}".format(framework, name), source=sources)
    info_plist = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleExecutable</key>
	<string>{name}</string>
	<key>CFBundleIdentifier</key>
	<string>com.displayxr.godot.{target}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>{name}</string>
	<key>CFBundlePackageType</key>
	<string>FMWK</string>
	<key>CFBundleShortVersionString</key>
	<string>{version}</string>
	<key>CFBundleSupportedPlatforms</key>
	<array>
		<string>MacOSX</string>
	</array>
	<key>CFBundleVersion</key>
	<string>{version}</string>
	<key>LSMinimumSystemVersion</key>
	<string>{minimum}</string>
</dict>
</plist>
""".format(name=name, target=env["target"].replace("_", "-"), version=plugin_version, minimum=MACOS_MINIMUM)

    def write_text(target, source, env):
        with open(str(target[0]), "w", encoding="utf-8", newline="\n") as out:
            out.write(source[0].read())

    library += plugin_env.Command("{}/Resources/Info.plist".format(framework), plugin_env.Value(info_plist), write_text)
else:
    library = plugin_env.SharedLibrary(
        "project/addons/displayxr/bin/libdisplayxr{}{}".format(env["suffix"], env["SHLIBSUFFIX"]),
        source=sources,
    )

if env["platform"] == "linux":
    Depends(library, "src/linux_exports.map")

Default(library)
