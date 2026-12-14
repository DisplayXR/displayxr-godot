// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_runtime.h"

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/variant/dictionary.hpp>

#ifdef _WIN32
#include "dxr_d3d12.h"
#endif

using namespace godot;

namespace dxr {

namespace {

// Loader <-> runtime negotiation structs (openxr_loader_negotiation.h, which
// is not vendored). The *ApiVersion fields are XrVersion (64-bit): declaring
// them 32-bit shifts getInstanceProcAddr and the runtime reads the wrong
// offsets (displayxr-unreal #76).
struct NegotiateLoaderInfo {
	uint32_t structType; // XR_LOADER_INTERFACE_STRUCT_LOADER_INFO = 1
	uint32_t structVersion;
	size_t structSize;
	uint32_t minInterfaceVersion;
	uint32_t maxInterfaceVersion;
	XrVersion minApiVersion;
	XrVersion maxApiVersion;
};

struct NegotiateRuntimeRequest {
	uint32_t structType; // XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST = 3
	uint32_t structVersion;
	size_t structSize;
	uint32_t runtimeInterfaceVersion;
	XrVersion runtimeApiVersion;
	PFN_xrGetInstanceProcAddr getInstanceProcAddr;
};

static_assert(sizeof(XrVersion) == sizeof(uint64_t), "XrVersion must be 64-bit");

typedef XrResult(XRAPI_PTR *PFN_NegotiateLoaderRuntimeInterface)(
		const NegotiateLoaderInfo *loaderInfo, NegotiateRuntimeRequest *runtimeRequest);

} // namespace

String Runtime::find_manifest() {
	OS *os = OS::get_singleton();
	if (os && os->has_environment("XR_RUNTIME_JSON")) {
		String env_path = os->get_environment("XR_RUNTIME_JSON");
		if (!env_path.is_empty()) {
			return env_path;
		}
	}

#ifdef _WIN32
	HKEY key = nullptr;
	String result;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", 0, KEY_READ, &key) == ERROR_SUCCESS) {
		wchar_t buffer[1024] = {};
		DWORD size = sizeof(buffer) - sizeof(wchar_t);
		DWORD type = 0;
		if (RegQueryValueExW(key, L"ActiveRuntime", nullptr, &type, (LPBYTE)buffer, &size) == ERROR_SUCCESS && type == REG_SZ) {
			result = String(buffer);
		}
		RegCloseKey(key);
	}
	return result;
#else
	// The OpenXR loader's search order on Linux.
	String config_home = os ? os->get_environment("XDG_CONFIG_HOME") : String();
	if (config_home.is_empty() && os && os->has_environment("HOME")) {
		config_home = os->get_environment("HOME").path_join(".config");
	}
	const String candidates[] = {
		config_home.is_empty() ? String() : config_home.path_join("openxr/1/active_runtime.json"),
		"/etc/xdg/openxr/1/active_runtime.json",
		"/etc/openxr/1/active_runtime.json",
	};
	for (const String &path : candidates) {
		if (!path.is_empty() && FileAccess::file_exists(path)) {
			return path;
		}
	}
	return String();
#endif
}

bool Runtime::read_manifest(const String &p_manifest, String &r_name, String &r_library, bool p_quiet) {
	Ref<FileAccess> file = FileAccess::open(p_manifest, FileAccess::READ);
	if (file.is_null()) {
		if (!p_quiet) {
			log_warn("cannot read the runtime manifest ", p_manifest);
		}
		return false;
	}
	Variant parsed = JSON::parse_string(file->get_as_text());
	if (parsed.get_type() != Variant::DICTIONARY) {
		if (!p_quiet) {
			log_warn("the runtime manifest is not a JSON object: ", p_manifest);
		}
		return false;
	}
	Dictionary root = parsed;
	Dictionary runtime = root.get("runtime", Dictionary());
	r_name = runtime.get("name", String());
	String lib = runtime.get("library_path", String());
	if (lib.is_empty()) {
		if (!p_quiet) {
			log_warn("the runtime manifest names no library: ", p_manifest);
		}
		return false;
	}
	// library_path may be relative to the manifest's folder.
	if (lib.is_relative_path()) {
		lib = p_manifest.replace("\\", "/").get_base_dir().path_join(lib);
	}
	r_library = lib.simplify_path();
	return true;
}

bool Runtime::probe() {
	const String manifest = find_manifest();
	String name;
	String library;
	if (manifest.is_empty() || !read_manifest(manifest, name, library, true)) {
		return false;
	}
	return (name.containsn("DisplayXR") || library.get_file().containsn("DisplayXR")) && FileAccess::file_exists(library);
}

bool Runtime::load() {
	if (is_loaded()) {
		return true;
	}

#ifdef _WIN32
	manifest_path = find_manifest();
	if (manifest_path.is_empty()) {
		log_warn("no active OpenXR runtime is registered (is DisplayXR installed?)");
		return false;
	}
	String runtime_name;
	if (!read_manifest(manifest_path, runtime_name, library_path, false)) {
		return false;
	}

	// The runtime DLL imports siblings from its own folder (cjson.dll,
	// pthreadVC3.dll, ...). Preload them by absolute path, then load the
	// runtime with its folder on the dependency search path; a host that
	// hardens its DLL search would otherwise fail with error 126.
	const DWORD flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
	const String dir = library_path.get_base_dir();
	static const char *deps[] = { "cjson.dll", "pthreadVCE3.dll", "pthreadVC3.dll", "SDL2.dll" };
	for (const char *dep : deps) {
		String dep_path = dir.path_join(dep).replace("/", "\\");
		if (FileAccess::file_exists(dep_path)) {
			LoadLibraryExW((LPCWSTR)dep_path.wide_string().get_data(), nullptr, flags);
		}
	}

	const String win_path = library_path.replace("/", "\\");
	HMODULE handle = LoadLibraryExW((LPCWSTR)win_path.wide_string().get_data(), nullptr, flags);
	if (!handle) {
		log_warn("could not load the runtime DLL ", win_path, " (error ", (int64_t)GetLastError(), ")");
		return false;
	}
	module = handle;

	auto negotiate = reinterpret_cast<PFN_NegotiateLoaderRuntimeInterface>(
			reinterpret_cast<void *>(GetProcAddress(handle, "xrNegotiateLoaderRuntimeInterface")));
	if (negotiate) {
		NegotiateLoaderInfo info = {};
		info.structType = 1;
		info.structVersion = 1;
		info.structSize = sizeof(info);
		info.minInterfaceVersion = 1;
		info.maxInterfaceVersion = 1;
		info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
		info.maxApiVersion = XR_MAKE_VERSION(1, 1, 0);

		NegotiateRuntimeRequest request = {};
		request.structType = 3;
		request.structVersion = 1;
		request.structSize = sizeof(request);

		XrResult result = negotiate(&info, &request);
		if (XR_SUCCEEDED(result) && request.getInstanceProcAddr) {
			get_instance_proc_addr = request.getInstanceProcAddr;
			log_info("loaded runtime ", win_path, " (in-process)");
			return true;
		}
		log_warn("runtime negotiation failed (", xr_str(result), "), trying the direct export");
	}

	get_instance_proc_addr = reinterpret_cast<PFN_xrGetInstanceProcAddr>(
			reinterpret_cast<void *>(GetProcAddress(handle, "xrGetInstanceProcAddr")));
	if (get_instance_proc_addr) {
		log_info("loaded runtime ", win_path, " (direct export)");
		return true;
	}

	log_warn("the runtime DLL has no OpenXR entry point: ", win_path);
	unload();
	return false;
#else
	log_warn("this platform is not supported yet");
	return false;
#endif
}

void Runtime::unload() {
	get_instance_proc_addr = nullptr;
#ifdef _WIN32
	if (module) {
		FreeLibrary((HMODULE)module);
		module = nullptr;
	}
#endif
}

const char *result_name(XrResult p_result) {
	switch (p_result) {
		case XR_SUCCESS:
			return "XR_SUCCESS";
		case XR_TIMEOUT_EXPIRED:
			return "XR_TIMEOUT_EXPIRED";
		case XR_SESSION_LOSS_PENDING:
			return "XR_SESSION_LOSS_PENDING";
		case XR_EVENT_UNAVAILABLE:
			return "XR_EVENT_UNAVAILABLE";
		case XR_SESSION_NOT_FOCUSED:
			return "XR_SESSION_NOT_FOCUSED";
		case XR_FRAME_DISCARDED:
			return "XR_FRAME_DISCARDED";
		case XR_ERROR_VALIDATION_FAILURE:
			return "XR_ERROR_VALIDATION_FAILURE";
		case XR_ERROR_RUNTIME_FAILURE:
			return "XR_ERROR_RUNTIME_FAILURE";
		case XR_ERROR_OUT_OF_MEMORY:
			return "XR_ERROR_OUT_OF_MEMORY";
		case XR_ERROR_API_VERSION_UNSUPPORTED:
			return "XR_ERROR_API_VERSION_UNSUPPORTED";
		case XR_ERROR_INITIALIZATION_FAILED:
			return "XR_ERROR_INITIALIZATION_FAILED";
		case XR_ERROR_FUNCTION_UNSUPPORTED:
			return "XR_ERROR_FUNCTION_UNSUPPORTED";
		case XR_ERROR_FEATURE_UNSUPPORTED:
			return "XR_ERROR_FEATURE_UNSUPPORTED";
		case XR_ERROR_EXTENSION_NOT_PRESENT:
			return "XR_ERROR_EXTENSION_NOT_PRESENT";
		case XR_ERROR_INSTANCE_LOST:
			return "XR_ERROR_INSTANCE_LOST";
		case XR_ERROR_SESSION_RUNNING:
			return "XR_ERROR_SESSION_RUNNING";
		case XR_ERROR_SESSION_NOT_RUNNING:
			return "XR_ERROR_SESSION_NOT_RUNNING";
		case XR_ERROR_SESSION_LOST:
			return "XR_ERROR_SESSION_LOST";
		case XR_ERROR_SYSTEM_INVALID:
			return "XR_ERROR_SYSTEM_INVALID";
		case XR_ERROR_FORM_FACTOR_UNSUPPORTED:
			return "XR_ERROR_FORM_FACTOR_UNSUPPORTED";
		case XR_ERROR_FORM_FACTOR_UNAVAILABLE:
			return "XR_ERROR_FORM_FACTOR_UNAVAILABLE";
		case XR_ERROR_GRAPHICS_DEVICE_INVALID:
			return "XR_ERROR_GRAPHICS_DEVICE_INVALID";
		case XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING:
			return "XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING";
		case XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED:
			return "XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED";
		case XR_ERROR_CALL_ORDER_INVALID:
			return "XR_ERROR_CALL_ORDER_INVALID";
		case XR_ERROR_SESSION_NOT_READY:
			return "XR_ERROR_SESSION_NOT_READY";
		case XR_ERROR_SESSION_NOT_STOPPING:
			return "XR_ERROR_SESSION_NOT_STOPPING";
		case XR_ERROR_HANDLE_INVALID:
			return "XR_ERROR_HANDLE_INVALID";
		case XR_ERROR_LIMIT_REACHED:
			return "XR_ERROR_LIMIT_REACHED";
		case XR_ERROR_SIZE_INSUFFICIENT:
			return "XR_ERROR_SIZE_INSUFFICIENT";
		case XR_ERROR_TIME_INVALID:
			return "XR_ERROR_TIME_INVALID";
		case XR_ERROR_LAYER_INVALID:
			return "XR_ERROR_LAYER_INVALID";
		case XR_ERROR_LAYER_LIMIT_EXCEEDED:
			return "XR_ERROR_LAYER_LIMIT_EXCEEDED";
		case XR_ERROR_POSE_INVALID:
			return "XR_ERROR_POSE_INVALID";
		case XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED:
			return "XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED";
		default:
			return "XrResult";
	}
}

} // namespace dxr
