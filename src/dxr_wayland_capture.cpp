// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The Vulkan layer that finds the game's Wayland window (dxr_wayland.h).
//
// The layer is this library itself: the manifest's library_path is this
// module's own path, so the Vulkan loader's dlopen() returns the module Godot
// already loaded, and the layer and the plugin share these statics. The
// Vulkan types it needs are mirrored below, so no Vulkan header is needed.
//
// The chaining follows the loader's layer interface (version 2), as the Unity
// plugin's capture layer does: each hook takes its next function from the
// chain once, when its instance or device is made, never at call time (an
// older loader, such as Ubuntu 22.04's 1.3.204, answers a call-time lookup
// from the top of the chain, which is this layer, and a hook would then call
// itself).

#include "dxr_wayland.h"

#if defined(__linux__) && !defined(__ANDROID__)

#include "dxr_common.h"
#include "dxr_platform.h"

#include <godot_cpp/classes/project_settings.hpp>

#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <unistd.h>

namespace {

// Vulkan, mirrored (<vulkan/vulkan_core.h>, <vulkan/vk_layer.h>). Linux
// x86-64 and arm64: VKAPI_ATTR and VKAPI_CALL are empty, enums are 32-bit,
// and a non-dispatchable handle is 64-bit.
using VkResult = int32_t;
using VkStructureType = int32_t;
using VkFlags = uint32_t;
using VkInstance = struct VkInstance_T *;
using VkPhysicalDevice = struct VkPhysicalDevice_T *;
using VkDevice = struct VkDevice_T *;
using VkSurfaceKHR = uint64_t;
using VkSwapchainKHR = uint64_t;
struct VkAllocationCallbacks;
using PFN_vkVoidFunction = void (*)();
using PFN_vkGetInstanceProcAddr = PFN_vkVoidFunction (*)(VkInstance, const char *);
using PFN_vkGetDeviceProcAddr = PFN_vkVoidFunction (*)(VkDevice, const char *);
using PFN_GetPhysicalDeviceProcAddr = PFN_vkVoidFunction (*)(VkInstance, const char *);

constexpr VkResult VK_SUCCESS = 0;
constexpr VkResult VK_ERROR_INITIALIZATION_FAILED = -3;
constexpr VkResult VK_ERROR_EXTENSION_NOT_PRESENT = -7;
constexpr VkStructureType VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO = 47;
constexpr VkStructureType VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO = 48;
constexpr int32_t VK_LAYER_LINK_INFO = 0;
constexpr int32_t LAYER_NEGOTIATE_INTERFACE_STRUCT = 1;

// The first fields of every create-info: walked for the loader's link info.
struct VkBaseHeader {
	VkStructureType sType;
	const void *pNext;
};

struct VkLayerInstanceLink {
	VkLayerInstanceLink *pNext;
	PFN_vkGetInstanceProcAddr pfnNextGetInstanceProcAddr;
	PFN_GetPhysicalDeviceProcAddr pfnNextGetPhysicalDeviceProcAddr;
};

struct VkLayerInstanceCreateInfo {
	VkStructureType sType; // VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO
	const void *pNext;
	int32_t function; // VkLayerFunction
	union {
		VkLayerInstanceLink *pLayerInfo;
		void *other; // the union's other members, all pointer-sized or smaller
	} u;
};

struct VkLayerDeviceLink {
	VkLayerDeviceLink *pNext;
	PFN_vkGetInstanceProcAddr pfnNextGetInstanceProcAddr;
	PFN_vkGetDeviceProcAddr pfnNextGetDeviceProcAddr;
};

struct VkLayerDeviceCreateInfo {
	VkStructureType sType; // VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO
	const void *pNext;
	int32_t function; // VkLayerFunction
	union {
		VkLayerDeviceLink *pLayerInfo;
		void *other;
	} u;
};

struct VkNegotiateLayerInterface {
	int32_t sType; // LAYER_NEGOTIATE_INTERFACE_STRUCT
	void *pNext;
	uint32_t loaderLayerInterfaceVersion;
	PFN_vkGetInstanceProcAddr pfnGetInstanceProcAddr;
	PFN_vkGetDeviceProcAddr pfnGetDeviceProcAddr;
	PFN_GetPhysicalDeviceProcAddr pfnGetPhysicalDeviceProcAddr;
};

// VkWaylandSurfaceCreateInfoKHR.
struct VkWaylandSurfaceCreateInfo {
	VkStructureType sType;
	const void *pNext;
	VkFlags flags;
	void *display; // struct wl_display *
	void *surface; // struct wl_surface *
};
static_assert(offsetof(VkWaylandSurfaceCreateInfo, display) == 24 && offsetof(VkWaylandSurfaceCreateInfo, surface) == 32,
		"VkWaylandSurfaceCreateInfoKHR layout");

// VkSwapchainCreateInfoKHR, up to imageExtent (the rest is never read).
struct VkSwapchainCreateInfoHead {
	VkStructureType sType;
	const void *pNext;
	VkFlags flags;
	VkSurfaceKHR surface;
	uint32_t minImageCount;
	int32_t imageFormat;
	int32_t imageColorSpace;
	uint32_t imageWidth; // imageExtent
	uint32_t imageHeight;
};
static_assert(offsetof(VkSwapchainCreateInfoHead, surface) == 24 && offsetof(VkSwapchainCreateInfoHead, imageWidth) == 44,
		"VkSwapchainCreateInfoKHR layout");

using PFN_vkCreateInstance = VkResult (*)(const VkBaseHeader *, const VkAllocationCallbacks *, VkInstance *);
using PFN_vkDestroyInstance = void (*)(VkInstance, const VkAllocationCallbacks *);
using PFN_vkCreateDevice = VkResult (*)(VkPhysicalDevice, const VkBaseHeader *, const VkAllocationCallbacks *, VkDevice *);
using PFN_vkDestroyDevice = void (*)(VkDevice, const VkAllocationCallbacks *);
using PFN_vkCreateWaylandSurfaceKHR = VkResult (*)(VkInstance, const VkWaylandSurfaceCreateInfo *, const VkAllocationCallbacks *, VkSurfaceKHR *);
using PFN_vkDestroySurfaceKHR = void (*)(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks *);
using PFN_vkCreateSwapchainKHR = VkResult (*)(VkDevice, const VkSwapchainCreateInfoHead *, const VkAllocationCallbacks *, VkSwapchainKHR *);

/*
 * What the layer found. Written on Godot's threads (window surface and
 * swapchain creation), read on the main thread.
 */
std::mutex window_mutex;
void *game_display = nullptr;
void *game_surface = nullptr;
VkSurfaceKHR game_vk_surface = 0;
uint32_t game_width = 0;
uint32_t game_height = 0;

std::atomic<bool> installed{ false }; // armed in this process: only then do the hooks record

/*
 * The chain. The dispatch key (the first word of a dispatchable handle) is
 * shared by an instance and its physical devices, and by a device and its
 * queues.
 */
void *dispatch_key(const void *p_handle) {
	return *(void *const *)p_handle;
}

struct LayerInstance {
	void *key = nullptr;
	VkInstance instance = nullptr;
	PFN_vkGetInstanceProcAddr next_gipa = nullptr;
	PFN_vkDestroyInstance destroy_instance = nullptr;
	PFN_vkCreateWaylandSurfaceKHR create_wayland_surface = nullptr;
	PFN_vkDestroySurfaceKHR destroy_surface = nullptr;
};

struct LayerDevice {
	void *key = nullptr;
	PFN_vkGetDeviceProcAddr next_gdpa = nullptr;
	PFN_vkDestroyDevice destroy_device = nullptr;
	PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
};

std::mutex layer_mutex;
LayerInstance instances[8];
LayerDevice devices[8];

bool instance_for(const void *p_dispatchable, LayerInstance &r_instance) {
	std::lock_guard<std::mutex> lock(layer_mutex);
	void *key = dispatch_key(p_dispatchable);
	for (const LayerInstance &i : instances) {
		if (i.key == key) {
			r_instance = i;
			return true;
		}
	}
	return false;
}

bool device_for(VkDevice p_device, LayerDevice &r_device) {
	std::lock_guard<std::mutex> lock(layer_mutex);
	void *key = dispatch_key(p_device);
	for (const LayerDevice &d : devices) {
		if (d.key == key) {
			r_device = d;
			return true;
		}
	}
	return false;
}

VkResult layer_CreateInstance(const VkBaseHeader *p_info, const VkAllocationCallbacks *p_alloc, VkInstance *r_instance) {
	VkLayerInstanceCreateInfo *chain = (VkLayerInstanceCreateInfo *)p_info->pNext;
	while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO)) {
		chain = (VkLayerInstanceCreateInfo *)chain->pNext;
	}
	if (!chain || !chain->u.pLayerInfo) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const PFN_vkGetInstanceProcAddr next_gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
	const PFN_vkCreateInstance next_create = (PFN_vkCreateInstance)next_gipa(nullptr, "vkCreateInstance");
	if (!next_create) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const VkResult result = next_create(p_info, p_alloc, r_instance);
	if (result != VK_SUCCESS) {
		return result;
	}
	LayerInstance entry;
	entry.key = dispatch_key(*r_instance);
	entry.instance = *r_instance;
	entry.next_gipa = next_gipa;
	entry.destroy_instance = (PFN_vkDestroyInstance)next_gipa(*r_instance, "vkDestroyInstance");
	entry.create_wayland_surface = (PFN_vkCreateWaylandSurfaceKHR)next_gipa(*r_instance, "vkCreateWaylandSurfaceKHR");
	entry.destroy_surface = (PFN_vkDestroySurfaceKHR)next_gipa(*r_instance, "vkDestroySurfaceKHR");
	std::lock_guard<std::mutex> lock(layer_mutex);
	for (LayerInstance &i : instances) {
		if (!i.key) {
			i = entry;
			return result;
		}
	}
	fprintf(stderr, "DisplayXR: the window capture layer's instance table is full; an instance passes untracked.\n");
	return result;
}

void layer_DestroyInstance(VkInstance p_instance, const VkAllocationCallbacks *p_alloc) {
	if (!p_instance) {
		return;
	}
	void *key = dispatch_key(p_instance); // before the instance goes
	LayerInstance entry;
	if (instance_for(p_instance, entry) && entry.destroy_instance) {
		entry.destroy_instance(p_instance, p_alloc);
	}
	std::lock_guard<std::mutex> lock(layer_mutex);
	for (LayerInstance &i : instances) {
		if (i.key == key) {
			i = LayerInstance();
		}
	}
}

VkResult layer_CreateDevice(VkPhysicalDevice p_physical_device, const VkBaseHeader *p_info, const VkAllocationCallbacks *p_alloc, VkDevice *r_device) {
	VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)p_info->pNext;
	while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO)) {
		chain = (VkLayerDeviceCreateInfo *)chain->pNext;
	}
	if (!chain || !chain->u.pLayerInfo) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const PFN_vkGetInstanceProcAddr next_gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	const PFN_vkGetDeviceProcAddr next_gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
	LayerInstance instance; // a physical device shares its instance's key
	instance_for(p_physical_device, instance);
	const PFN_vkCreateDevice next_create = (PFN_vkCreateDevice)next_gipa(instance.instance, "vkCreateDevice");
	if (!next_create) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const VkResult result = next_create(p_physical_device, p_info, p_alloc, r_device);
	if (result != VK_SUCCESS) {
		return result;
	}
	LayerDevice entry;
	entry.key = dispatch_key(*r_device);
	entry.next_gdpa = next_gdpa;
	entry.destroy_device = (PFN_vkDestroyDevice)next_gdpa(*r_device, "vkDestroyDevice");
	entry.create_swapchain = (PFN_vkCreateSwapchainKHR)next_gdpa(*r_device, "vkCreateSwapchainKHR");
	std::lock_guard<std::mutex> lock(layer_mutex);
	for (LayerDevice &d : devices) {
		if (!d.key) {
			d = entry;
			return result;
		}
	}
	fprintf(stderr, "DisplayXR: the window capture layer's device table is full; a device passes untracked.\n");
	return result;
}

void layer_DestroyDevice(VkDevice p_device, const VkAllocationCallbacks *p_alloc) {
	if (!p_device) {
		return;
	}
	void *key = dispatch_key(p_device);
	LayerDevice entry;
	if (device_for(p_device, entry) && entry.destroy_device) {
		entry.destroy_device(p_device, p_alloc);
	}
	std::lock_guard<std::mutex> lock(layer_mutex);
	for (LayerDevice &d : devices) {
		if (d.key == key) {
			d = LayerDevice();
		}
	}
}

VkResult layer_CreateWaylandSurfaceKHR(VkInstance p_instance, const VkWaylandSurfaceCreateInfo *p_info, const VkAllocationCallbacks *p_alloc, VkSurfaceKHR *r_surface) {
	LayerInstance entry;
	if (!instance_for(p_instance, entry) || !entry.create_wayland_surface) {
		return VK_ERROR_EXTENSION_NOT_PRESENT;
	}
	const VkResult result = entry.create_wayland_surface(p_instance, p_info, p_alloc, r_surface);
	if (result != VK_SUCCESS || !p_info || !installed) {
		return result;
	}
	bool first = false;
	{
		// The first window surface is the game's main window: Godot makes it
		// when it makes its DisplayServer, before any other window and
		// before the runtime's session (whose own surface comes later, on an
		// instance that no longer loads this layer).
		std::lock_guard<std::mutex> lock(window_mutex);
		if (!game_surface) {
			game_display = p_info->display;
			game_surface = p_info->surface;
			game_vk_surface = *r_surface;
			first = true;
		}
	}
	if (first) {
		fprintf(stderr, "DisplayXR: found the game's Wayland window (wl_surface %p).\n", p_info->surface);
		dxr::disarm_wayland_window_capture("the game's window is found");
	}
	return result;
}

void layer_DestroySurfaceKHR(VkInstance p_instance, VkSurfaceKHR p_surface, const VkAllocationCallbacks *p_alloc) {
	{
		// Forgotten before it goes: Godot may destroy the wl_surface next.
		std::lock_guard<std::mutex> lock(window_mutex);
		if (p_surface && p_surface == game_vk_surface) {
			game_surface = nullptr;
			game_vk_surface = 0;
			game_width = 0;
			game_height = 0;
		}
	}
	LayerInstance entry;
	if (instance_for(p_instance, entry) && entry.destroy_surface) {
		entry.destroy_surface(p_instance, p_surface, p_alloc);
	}
}

VkResult layer_CreateSwapchainKHR(VkDevice p_device, const VkSwapchainCreateInfoHead *p_info, const VkAllocationCallbacks *p_alloc, VkSwapchainKHR *r_swapchain) {
	LayerDevice entry;
	if (!device_for(p_device, entry) || !entry.create_swapchain) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const VkResult result = entry.create_swapchain(p_device, p_info, p_alloc, r_swapchain);
	if (result == VK_SUCCESS && p_info) {
		std::lock_guard<std::mutex> lock(window_mutex);
		if (game_vk_surface && p_info->surface == game_vk_surface) {
			game_width = p_info->imageWidth;
			game_height = p_info->imageHeight;
		}
	}
	return result;
}

PFN_vkVoidFunction layer_GetDeviceProcAddr(VkDevice p_device, const char *p_name) {
	if (!std::strcmp(p_name, "vkGetDeviceProcAddr")) {
		return (PFN_vkVoidFunction)layer_GetDeviceProcAddr;
	}
	if (!std::strcmp(p_name, "vkDestroyDevice")) {
		return (PFN_vkVoidFunction)layer_DestroyDevice;
	}
	if (!std::strcmp(p_name, "vkCreateSwapchainKHR")) {
		return (PFN_vkVoidFunction)layer_CreateSwapchainKHR;
	}
	LayerDevice entry;
	return p_device && device_for(p_device, entry) ? entry.next_gdpa(p_device, p_name) : nullptr;
}

PFN_vkVoidFunction layer_GetInstanceProcAddr(VkInstance p_instance, const char *p_name) {
	if (!std::strcmp(p_name, "vkGetInstanceProcAddr")) {
		return (PFN_vkVoidFunction)layer_GetInstanceProcAddr;
	}
	if (!std::strcmp(p_name, "vkCreateInstance")) {
		return (PFN_vkVoidFunction)layer_CreateInstance;
	}
	if (!std::strcmp(p_name, "vkDestroyInstance")) {
		return (PFN_vkVoidFunction)layer_DestroyInstance;
	}
	if (!std::strcmp(p_name, "vkCreateDevice")) {
		return (PFN_vkVoidFunction)layer_CreateDevice;
	}
	if (!std::strcmp(p_name, "vkGetDeviceProcAddr")) {
		return (PFN_vkVoidFunction)layer_GetDeviceProcAddr;
	}
	if (!std::strcmp(p_name, "vkDestroyDevice")) {
		return (PFN_vkVoidFunction)layer_DestroyDevice;
	}
	if (!std::strcmp(p_name, "vkCreateSwapchainKHR")) {
		return (PFN_vkVoidFunction)layer_CreateSwapchainKHR;
	}
	if (!std::strcmp(p_name, "vkCreateWaylandSurfaceKHR")) {
		return (PFN_vkVoidFunction)layer_CreateWaylandSurfaceKHR;
	}
	if (!std::strcmp(p_name, "vkDestroySurfaceKHR")) {
		return (PFN_vkVoidFunction)layer_DestroySurfaceKHR;
	}
	if (!p_instance) {
		return nullptr;
	}
	// Everything else goes straight to the next in the chain.
	LayerInstance entry;
	return instance_for(p_instance, entry) ? entry.next_gipa(p_instance, p_name) : nullptr;
}

/*
 * Arming.
 */
#define DXR_CAPTURE_LAYER_NAME "VK_LAYER_DISPLAYXR_godot_window_capture"

std::mutex arm_mutex;
bool armed = false; // the environment points the loader at the layer now
std::string manifest_dir;
std::string manifest_path;
bool had_layer_path = false;
bool had_instance_layers = false;
std::string previous_layer_path;
std::string previous_instance_layers;

// The loader's own explicit-layer folders. VK_LAYER_PATH replaces them, so
// they follow ours: a layer the game or its user enables (validation) is
// still found while the capture is armed.
std::string default_explicit_layer_dirs() {
	const char *home = std::getenv("HOME");
	std::string out;
	auto add = [&](const std::string &p_base) {
		if (p_base.empty()) {
			return;
		}
		if (!out.empty()) {
			out += ':';
		}
		out += p_base + "/vulkan/explicit_layer.d";
	};
	auto add_list = [&](const char *p_variable, const char *p_default) {
		const char *value = std::getenv(p_variable);
		const std::string list = value && *value ? value : p_default;
		size_t start = 0;
		while (start <= list.size()) {
			size_t end = list.find(':', start);
			if (end == std::string::npos) {
				end = list.size();
			}
			add(list.substr(start, end - start));
			start = end + 1;
		}
	};
	auto dir_or = [&](const char *p_variable, const char *p_home_relative) -> std::string {
		const char *value = std::getenv(p_variable);
		if (value && *value) {
			return value;
		}
		return home && *home ? std::string(home) + p_home_relative : std::string();
	};
	add(dir_or("XDG_CONFIG_HOME", "/.config"));
	add_list("XDG_CONFIG_DIRS", "/etc/xdg");
	add("/etc");
	add(dir_or("XDG_DATA_HOME", "/.local/share"));
	add_list("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
	return out;
}

// Godot picks its display driver after the CORE level: the same choice, made
// early. Godot's "default" tries X11 first and Wayland only when X11 fails.
bool godot_will_run_on_wayland() {
	if (dxr::command_line_has("--headless")) {
		return false;
	}
	const std::string argument = dxr::command_line_value("--display-driver");
	if (!argument.empty()) {
		return argument == "wayland";
	}
	godot::String setting = "default";
	godot::ProjectSettings *ps = godot::ProjectSettings::get_singleton();
	if (ps) {
		setting = ps->get_setting_with_override("display/display_server/driver");
	}
	if (setting == "wayland") {
		return true;
	}
	if (setting != "default" && !setting.is_empty()) {
		return false;
	}
	const char *x_display = std::getenv("DISPLAY");
	const char *wayland_display = std::getenv("WAYLAND_DISPLAY");
	return (!x_display || !*x_display) && wayland_display && *wayland_display;
}

void restore_variable(const char *p_name, bool p_had, const std::string &p_value) {
	if (p_had) {
		setenv(p_name, p_value.c_str(), 1);
	} else {
		unsetenv(p_name);
	}
}

void disarm_at_exit() {
	dxr::disarm_wayland_window_capture("the game exits");
}

} // namespace

// The loader finds this by the name in the manifest.
extern "C" __attribute__((visibility("default"))) VkResult dxr_godot_vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *p_interface) {
	if (!p_interface || p_interface->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	if (p_interface->loaderLayerInterfaceVersion > 2) {
		p_interface->loaderLayerInterfaceVersion = 2;
	}
	p_interface->pfnGetInstanceProcAddr = layer_GetInstanceProcAddr;
	p_interface->pfnGetDeviceProcAddr = layer_GetDeviceProcAddr;
	p_interface->pfnGetPhysicalDeviceProcAddr = nullptr;
	return VK_SUCCESS;
}

namespace dxr {

void arm_wayland_window_capture() {
	std::lock_guard<std::mutex> lock(arm_mutex);
	if (installed) {
		return;
	}
	const char *off = std::getenv("DXR_GODOT_NO_WAYLAND_WEAVE");
	if (off && *off && std::string(off) != "0") {
		if (godot_will_run_on_wayland()) {
			log_info("Wayland: DXR_GODOT_NO_WAYLAND_WEAVE is set; the runtime opens its own window.");
		}
		return;
	}
	if (!godot_will_run_on_wayland()) {
		return;
	}
	Dl_info self = {};
	if (!dladdr((void *)&dxr_godot_vkNegotiateLoaderLayerInterfaceVersion, &self) || !self.dli_fname || self.dli_fname[0] != '/') {
		log_warn("Wayland: could not find this library's path; the runtime opens its own window.");
		return;
	}
	const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR");
	std::string dir_template = std::string(runtime_dir && *runtime_dir ? runtime_dir : "/tmp") + "/displayxr-godot-XXXXXX";
	if (!mkdtemp(dir_template.data())) {
		log_warn("Wayland: could not make a folder for the window capture layer; the runtime opens its own window.");
		return;
	}
	manifest_dir = dir_template;
	manifest_path = manifest_dir + "/displayxr_godot_window_capture.json";
	FILE *file = fopen(manifest_path.c_str(), "wx");
	if (!file) {
		rmdir(manifest_dir.c_str());
		log_warn("Wayland: could not write the window capture layer's manifest; the runtime opens its own window.");
		return;
	}
	// The path goes into JSON: escape what JSON requires.
	std::string library;
	for (const char *c = self.dli_fname; *c; c++) {
		if (*c == '"' || *c == '\\') {
			library += '\\';
		}
		library += *c;
	}
	fprintf(file,
			"{\n"
			"  \"file_format_version\": \"1.1.2\",\n"
			"  \"layer\": {\n"
			"    \"name\": \"" DXR_CAPTURE_LAYER_NAME "\",\n"
			"    \"type\": \"GLOBAL\",\n"
			"    \"library_path\": \"%s\",\n"
			"    \"api_version\": \"1.3.0\",\n"
			"    \"implementation_version\": \"1\",\n"
			"    \"description\": \"DisplayXR Godot plugin: finds the game's Wayland window\",\n"
			"    \"functions\": {\n"
			"      \"vkNegotiateLoaderLayerInterfaceVersion\": \"dxr_godot_vkNegotiateLoaderLayerInterfaceVersion\"\n"
			"    }\n"
			"  }\n"
			"}\n",
			library.c_str());
	fclose(file);

	const char *layer_path = std::getenv("VK_LAYER_PATH");
	const char *instance_layers = std::getenv("VK_INSTANCE_LAYERS");
	had_layer_path = layer_path != nullptr;
	had_instance_layers = instance_layers != nullptr;
	previous_layer_path = layer_path ? layer_path : "";
	previous_instance_layers = instance_layers ? instance_layers : "";
	const std::string path = manifest_dir + ":" + (layer_path && *layer_path ? std::string(layer_path) : default_explicit_layer_dirs());
	const std::string layers = std::string(DXR_CAPTURE_LAYER_NAME) + (instance_layers && *instance_layers ? ":" + std::string(instance_layers) : std::string());
	setenv("VK_LAYER_PATH", path.c_str(), 1);
	setenv("VK_INSTANCE_LAYERS", layers.c_str(), 1);
	armed = true;
	installed = true;
	// A game that ends before it makes a window leaves nothing behind.
	atexit(disarm_at_exit);
	log_info("Wayland: looking for the game window through a Vulkan layer, so the 3D image goes into it.");
}

void disarm_wayland_window_capture(const char *p_why) {
	std::lock_guard<std::mutex> lock(arm_mutex);
	if (!armed) {
		return;
	}
	armed = false;
	restore_variable("VK_LAYER_PATH", had_layer_path, previous_layer_path);
	restore_variable("VK_INSTANCE_LAYERS", had_instance_layers, previous_instance_layers);
	unlink(manifest_path.c_str());
	rmdir(manifest_dir.c_str());
	// Not through Godot's print: this can run on Godot's rendering setup or
	// at exit.
	fprintf(stderr, "DisplayXR: the window capture layer is off (%s).\n", p_why ? p_why : "");
}

bool wayland_window_capture_armed() {
	return installed;
}

bool wayland_game_window(void *&r_display, void *&r_surface) {
	std::lock_guard<std::mutex> lock(window_mutex);
	r_display = game_display;
	r_surface = game_surface;
	return game_display && game_surface;
}

void wayland_game_window_size(uint32_t &r_width, uint32_t &r_height) {
	std::lock_guard<std::mutex> lock(window_mutex);
	r_width = game_width;
	r_height = game_height;
}

} // namespace dxr

#else

namespace dxr {

void arm_wayland_window_capture() {}
void disarm_wayland_window_capture(const char *) {}
bool wayland_window_capture_armed() {
	return false;
}
bool wayland_game_window(void *&r_display, void *&r_surface) {
	r_display = nullptr;
	r_surface = nullptr;
	return false;
}
void wayland_game_window_size(uint32_t &r_width, uint32_t &r_height) {
	r_width = 0;
	r_height = 0;
}

} // namespace dxr

#endif
