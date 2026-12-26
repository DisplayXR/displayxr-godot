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
#include <vector>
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
		void *other; // the union's other members (never read here)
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

// Grow as needed (an instance or device the layer could not track would get
// no functions). Never freed: a Vulkan call can come after the library's
// static destructors at exit.
std::mutex layer_mutex;
std::vector<LayerInstance> &instances = *new std::vector<LayerInstance>();
std::vector<LayerDevice> &devices = *new std::vector<LayerDevice>();

template <typename T>
void add_entry(std::vector<T> &r_table, const T &p_entry) {
	for (T &e : r_table) {
		if (!e.key) {
			e = p_entry;
			return;
		}
	}
	r_table.push_back(p_entry);
}

// Takes the entry out of the table before the object goes: a new object can
// get the same dispatch key as soon as the next layer has destroyed it.
template <typename T>
bool take_entry(std::vector<T> &r_table, void *p_key, T &r_entry) {
	for (T &e : r_table) {
		if (e.key == p_key) {
			r_entry = e;
			e = T();
			return true;
		}
	}
	return false;
}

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
	add_entry(instances, entry);
	return result;
}

void layer_DestroyInstance(VkInstance p_instance, const VkAllocationCallbacks *p_alloc) {
	if (!p_instance) {
		return;
	}
	LayerInstance entry;
	bool found = false;
	{
		std::lock_guard<std::mutex> lock(layer_mutex);
		found = take_entry(instances, dispatch_key(p_instance), entry);
	}
	if (found && entry.destroy_instance) {
		entry.destroy_instance(p_instance, p_alloc);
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
	add_entry(devices, entry);
	return result;
}

void layer_DestroyDevice(VkDevice p_device, const VkAllocationCallbacks *p_alloc) {
	if (!p_device) {
		return;
	}
	LayerDevice entry;
	bool found = false;
	{
		std::lock_guard<std::mutex> lock(layer_mutex);
		found = take_entry(devices, dispatch_key(p_device), entry);
	}
	if (found && entry.destroy_device) {
		entry.destroy_device(p_device, p_alloc);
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
	LayerDevice entry;
	if (!p_device || !device_for(p_device, entry)) {
		return nullptr;
	}
	// A device without VK_KHR_swapchain gets no swapchain hook (NULL, as the
	// next in the chain answers).
	if (!std::strcmp(p_name, "vkCreateSwapchainKHR")) {
		return entry.create_swapchain ? (PFN_vkVoidFunction)layer_CreateSwapchainKHR : nullptr;
	}
	return entry.next_gdpa(p_device, p_name);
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
	if (!p_instance) {
		return nullptr;
	}
	LayerInstance entry;
	if (!instance_for(p_instance, entry)) {
		return nullptr;
	}
	// The WSI hooks only where the instance has the function (NULL otherwise,
	// as the next in the chain answers).
	if (!std::strcmp(p_name, "vkCreateWaylandSurfaceKHR")) {
		return entry.create_wayland_surface ? (PFN_vkVoidFunction)layer_CreateWaylandSurfaceKHR : nullptr;
	}
	if (!std::strcmp(p_name, "vkDestroySurfaceKHR")) {
		return entry.destroy_surface ? (PFN_vkVoidFunction)layer_DestroySurfaceKHR : nullptr;
	}
	if (!std::strcmp(p_name, "vkCreateSwapchainKHR")) {
		// Device-level, also asked through the instance: hooked when the
		// driver below has it.
		return entry.next_gipa(p_instance, p_name) ? (PFN_vkVoidFunction)layer_CreateSwapchainKHR : nullptr;
	}
	// Everything else goes straight to the next in the chain.
	return entry.next_gipa(p_instance, p_name);
}

/*
 * Arming.
 */
#define DXR_CAPTURE_LAYER_NAME "VK_LAYER_DISPLAYXR_godot_window_capture"

std::mutex arm_mutex;
bool armed = false; // the environment points the loader at the layer now
std::string manifest_dir;
std::string manifest_path;

// One environment variable the plugin set, and what to put back.
struct SavedVariable {
	const char *name = nullptr;
	bool set = false; // set by the plugin while armed
	bool had = false; // was set before
	std::string previous;
	std::string ours; // the value the plugin set
};
SavedVariable saved_layer_path;
SavedVariable saved_instance_layers;

void set_variable(SavedVariable &r_saved, const char *p_name, const std::string &p_value) {
	const char *previous = std::getenv(p_name);
	r_saved.name = p_name;
	r_saved.had = previous != nullptr;
	r_saved.previous = previous ? previous : "";
	r_saved.ours = p_value;
	r_saved.set = setenv(p_name, p_value.c_str(), 1) == 0;
}

// Put back only if nobody changed it meanwhile.
void restore_variable(SavedVariable &r_saved) {
	if (!r_saved.set) {
		return;
	}
	r_saved.set = false;
	const char *now = std::getenv(r_saved.name);
	if (!now || r_saved.ours != now) {
		return;
	}
	if (r_saved.had) {
		setenv(r_saved.name, r_saved.previous.c_str(), 1);
	} else {
		unsetenv(r_saved.name);
	}
}

// The loader's own explicit-layer folders. VK_LAYER_PATH replaces them, so
// on a loader without VK_ADD_LAYER_PATH they follow ours: a layer the runtime
// or the user enables (the runtime's queue lock, validation) is still found
// while the capture is armed. The loader's order (loader.c).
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

// The Vulkan loader's version (vkEnumerateInstanceVersion answers the
// loader's own, patch included), 0 if unknown. libvulkan stays loaded:
// Godot loads it next anyway.
uint32_t vulkan_loader_version() {
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib) {
		return 0;
	}
	using PFN_vkEnumerateInstanceVersion = VkResult (*)(uint32_t *);
	const PFN_vkEnumerateInstanceVersion enumerate_version = (PFN_vkEnumerateInstanceVersion)dlsym(lib, "vkEnumerateInstanceVersion");
	uint32_t version = 0;
	if (!enumerate_version || enumerate_version(&version) != VK_SUCCESS) {
		return 0;
	}
	return version;
}

// VK_ADD_LAYER_PATH came with loader 1.3.207 (Ubuntu 22.04 has 1.3.204).
bool loader_has_add_layer_path(uint32_t p_version) {
	const uint32_t major = (p_version >> 22) & 0x7f;
	const uint32_t minor = (p_version >> 12) & 0x3ff;
	const uint32_t patch = p_version & 0xfff;
	return major > 1 || (major == 1 && (minor > 3 || (minor == 3 && patch >= 207)));
}

// A project setting, or p_default when the project does not set it (no
// warning, unlike get_setting_with_override on a setting not defined yet).
godot::String project_string(godot::ProjectSettings *p_ps, const char *p_name, const godot::String &p_default) {
	if (!p_ps || !p_ps->has_setting(p_name)) {
		return p_default;
	}
	const godot::Variant value = p_ps->get_setting(p_name);
	if (value.get_type() != godot::Variant::STRING && value.get_type() != godot::Variant::STRING_NAME) {
		return p_default;
	}
	const godot::String text = value;
	return text.is_empty() ? p_default : text;
}

// Under the driver Godot picks: "default", and a name Godot does not know,
// take its first driver, X11, and fall back to Wayland when X11 fails (no X
// display). So in a desktop session that has both, a game runs on XWayland
// unless told otherwise.
bool driver_runs_on_wayland(const godot::String &p_driver) {
	if (p_driver == "wayland") {
		return true;
	}
	if (p_driver == "x11" || p_driver == "headless") {
		return false;
	}
	const char *x_display = std::getenv("DISPLAY");
	const char *wayland_display = std::getenv("WAYLAND_DISPLAY");
	return (!x_display || !*x_display) && wayland_display && *wayland_display;
}

// Godot picks its display driver after the OpenXR module starts: the same
// choice, made early.
bool godot_will_run_on_wayland() {
	if (dxr::command_line_has("--headless")) {
		return false;
	}
	const std::string argument = dxr::command_line_value("--display-driver");
	if (!argument.empty()) {
		return driver_runs_on_wayland(godot::String::utf8(argument.c_str()));
	}
	// As Godot reads it (with every feature override) once Godot has defined
	// it, before the OpenXR module starts; else the project's own values.
	godot::ProjectSettings *ps = godot::ProjectSettings::get_singleton();
	godot::String setting = "default";
	if (ps && ps->has_setting("display/display_server/driver")) {
		const godot::Variant value = ps->get_setting_with_override("display/display_server/driver");
		if (value.get_type() == godot::Variant::STRING || value.get_type() == godot::Variant::STRING_NAME) {
			const godot::String text = value;
			setting = text.is_empty() ? godot::String("default") : text;
		}
	} else {
		setting = project_string(ps, "display/display_server/driver.linuxbsd", project_string(ps, "display/display_server/driver", "default"));
	}
	return driver_runs_on_wayland(setting);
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

bool wayland_window_capture_wanted() {
	if (!godot_will_run_on_wayland()) {
		return false;
	}
	static bool said = false;
	const char *off = std::getenv("DXR_GODOT_NO_WAYLAND_WEAVE");
	if (off && *off && std::string(off) != "0") {
		if (!said) {
			said = true;
			log_info("Wayland: DXR_GODOT_NO_WAYLAND_WEAVE is set; the runtime opens its own window.");
		}
		return false;
	}
	// In the editor's Game tab Godot nests the game's window in the editor's
	// (its Wayland embedder): the runtime cannot tell where it is on the
	// panel there.
	if (!command_line_value("--wid").empty()) {
		if (!said) {
			said = true;
			log_info("Wayland: the game runs inside the editor's Game tab; the runtime opens its own window.");
		}
		return false;
	}
	return true;
}

void arm_wayland_window_capture() {
	std::lock_guard<std::mutex> lock(arm_mutex);
	if (installed) {
		return;
	}
	// The path as the library was loaded can be relative (a game exported into
	// the project's folder and started from there).
	Dl_info self = {};
	char *resolved = dladdr((void *)&dxr_godot_vkNegotiateLoaderLayerInterfaceVersion, &self) && self.dli_fname ? realpath(self.dli_fname, nullptr) : nullptr;
	const std::string library_path = resolved ? resolved : "";
	free(resolved);
	if (library_path.empty()) {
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
	for (const char c : library_path) {
		if (c == '"' || c == '\\') {
			library += '\\';
		}
		library += c;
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
	if (fclose(file) != 0) {
		unlink(manifest_path.c_str());
		rmdir(manifest_dir.c_str());
		log_warn("Wayland: could not write the window capture layer's manifest; the runtime opens its own window.");
		return;
	}

	// The folder: added to the loader's own where it can (VK_ADD_LAYER_PATH),
	// else VK_LAYER_PATH with the loader's folders after it. A VK_LAYER_PATH
	// already set (even empty) makes the loader search only it, and ignore
	// VK_ADD_LAYER_PATH: the folder goes in front of it.
	const bool add_path = std::getenv("VK_LAYER_PATH") == nullptr && loader_has_add_layer_path(vulkan_loader_version());
	const char *path_variable = add_path ? "VK_ADD_LAYER_PATH" : "VK_LAYER_PATH";
	const char *previous_path = std::getenv(path_variable);
	std::string path = manifest_dir;
	if (previous_path && *previous_path) {
		path += ":" + std::string(previous_path);
	} else if (!add_path) {
		path += ":" + default_explicit_layer_dirs();
	}
	const char *previous_layers = std::getenv("VK_INSTANCE_LAYERS");
	const std::string layers = std::string(DXR_CAPTURE_LAYER_NAME) + (previous_layers && *previous_layers ? ":" + std::string(previous_layers) : std::string());
	// The runtime's threads already run (it was loaded with xrCreateInstance).
	// With glibc before 2.41, adding a variable can move the environment's
	// array while another thread reads it with getenv(): a short window at
	// start-up, and on disarm, which the Unity plugin shares.
	set_variable(saved_layer_path, path_variable, path);
	set_variable(saved_instance_layers, "VK_INSTANCE_LAYERS", layers);
	armed = true;
	installed = true;
	// A game that ends before it makes a window leaves nothing behind.
	atexit(disarm_at_exit);
	log_info("Wayland: looking for the game window through a Vulkan layer (", path_variable, "), so the 3D image goes into it.");
}

void disarm_wayland_window_capture(const char *p_why) {
	std::lock_guard<std::mutex> lock(arm_mutex);
	if (!armed) {
		return;
	}
	armed = false;
	restore_variable(saved_layer_path);
	restore_variable(saved_instance_layers);
	unlink(manifest_path.c_str());
	rmdir(manifest_dir.c_str());
	// Not through Godot's print: this can run inside Godot's window surface
	// creation or at exit.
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

bool wayland_window_capture_wanted() {
	return false;
}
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
