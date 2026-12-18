// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_platform.h"

#include "dxr_common.h"

#include <godot_cpp/classes/project_settings.hpp>

#include <cstdio>
#include <cstdlib>
#include <vector>

#if defined(_WIN32)
#include "dxr_d3d12.h"
#include <dxgi.h>
#include <shellapi.h>
#include <shlobj.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#else
#include <fstream>
#include <iterator>
#endif

#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace dxr {

namespace {

// Godot's thread model setting: 2 = a separate render thread.
constexpr int THREAD_MODEL_SEPARATE = 2;

#ifdef _WIN32

const HANDLE PER_MONITOR_AWARE_V2 = (HANDLE)(intptr_t)-4; // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2

std::string to_utf8(const wchar_t *p_text) {
	if (!p_text || !*p_text) {
		return std::string();
	}
	const int size = WideCharToMultiByte(CP_UTF8, 0, p_text, -1, nullptr, 0, nullptr, nullptr);
	if (size <= 1) {
		return std::string();
	}
	std::string out((size_t)size - 1, '\0');
	WideCharToMultiByte(CP_UTF8, 0, p_text, -1, out.data(), size, nullptr, nullptr);
	return out;
}

std::vector<std::string> process_arguments() {
	std::vector<std::string> args;
	int count = 0;
	LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &count);
	if (!argv) {
		return args;
	}
	for (int i = 0; i < count; i++) {
		args.push_back(to_utf8(argv[i]));
	}
	LocalFree(argv);
	return args;
}

#elif defined(__APPLE__)

std::vector<std::string> process_arguments() {
	// macOS has no /proc: the arguments the process started with.
	std::vector<std::string> args;
	const int count = *_NSGetArgc();
	char **argv = *_NSGetArgv();
	for (int i = 0; i < count && argv && argv[i]; i++) {
		args.push_back(argv[i]);
	}
	return args;
}

#else

std::vector<std::string> process_arguments() {
	std::vector<std::string> args;
	std::ifstream file("/proc/self/cmdline", std::ios::binary);
	if (!file) {
		return args;
	}
	const std::string all((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	size_t start = 0;
	while (start < all.size()) {
		const size_t end = all.find('\0', start);
		args.push_back(all.substr(start, end == std::string::npos ? std::string::npos : end - start));
		if (end == std::string::npos) {
			break;
		}
		start = end + 1;
	}
	return args;
}

#endif

} // namespace

std::string command_line_value(const char *p_option) {
	const std::vector<std::string> args = process_arguments();
	std::string value;
	for (size_t i = 0; i + 1 < args.size(); i++) {
		if (args[i] == "--" || args[i] == "++") {
			break; // the game's own arguments follow
		}
		if (args[i] == p_option) {
			value = args[i + 1];
		}
	}
	return value;
}

bool command_line_has(const char *p_option) {
	const std::vector<std::string> args = process_arguments();
	for (size_t i = 0; i < args.size(); i++) {
		if (args[i] == "--" || args[i] == "++") {
			break;
		}
		if (args[i] == p_option) {
			return true;
		}
	}
	return false;
}

int xr_mode_argument() {
	const std::string value = command_line_value("--xr-mode");
	return value == "on" ? 1 : (value == "off" ? 0 : -1);
}

bool is_render_thread_separate() {
	const std::string value = command_line_value("--render-thread");
	if (!value.empty()) {
		return value == "separate";
	}
	// Read as Godot reads it: with feature overrides (thread_model.windows, ...).
	godot::ProjectSettings *ps = godot::ProjectSettings::get_singleton();
	return ps && (int)ps->get_setting_with_override("rendering/driver/threads/thread_model") == THREAD_MODEL_SEPARATE;
}

#ifdef _WIN32

bool make_process_per_monitor_dpi_aware() {
	// Loaded by name: these exist from Windows 10 1607 / 1703 on.
	HMODULE user32 = GetModuleHandleW(L"user32.dll");
	if (!user32) {
		return false;
	}
	typedef BOOL(WINAPI * SetContextFn)(HANDLE);
	typedef HANDLE(WINAPI * GetThreadContextFn)();
	typedef int(WINAPI * GetAwarenessFn)(HANDLE);
	auto set_context = (SetContextFn)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
	auto get_thread_context = (GetThreadContextFn)(void *)GetProcAddress(user32, "GetThreadDpiAwarenessContext");
	auto get_awareness = (GetAwarenessFn)(void *)GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext");
	if (!set_context || !get_thread_context || !get_awareness) {
		log_warn("this Windows version cannot make the game per-monitor DPI aware; on a 3D display with another scale than the main monitor the image will be stretched.");
		return false;
	}

	const int AWARENESS_PER_MONITOR = 2; // DPI_AWARENESS_PER_MONITOR_AWARE
	if (set_context(PER_MONITOR_AWARE_V2)) {
		log_info("the game is per-monitor DPI aware.");
		return true;
	}
	// Already set (by a manifest or the host): fine if it is per-monitor.
	if (get_awareness(get_thread_context()) == AWARENESS_PER_MONITOR) {
		return true;
	}
	log_warn("could not make the game per-monitor DPI aware (error ", (int64_t)GetLastError(),
			"); on a 3D display with another scale than the main monitor the image will be stretched.");
	return false;
}

void *find_game_window() {
	// Godot's windows use the class "Engine". The main window is the first
	// one Godot made; at session creation it is the only top-level one. In
	// the editor's Game tab it is owned by the editor's window, in another
	// process; a window owned by one of ours is a popup.
	struct Search {
		DWORD pid;
		HWND found;
	} search = { GetCurrentProcessId(), nullptr };
	EnumWindows(
			[](HWND p_hwnd, LPARAM p_param) -> BOOL {
				Search *s = reinterpret_cast<Search *>(p_param);
				DWORD pid = 0;
				GetWindowThreadProcessId(p_hwnd, &pid);
				if (pid != s->pid) {
					return TRUE;
				}
				if (HWND owner = GetParent(p_hwnd)) {
					DWORD owner_pid = 0;
					GetWindowThreadProcessId(owner, &owner_pid);
					if (owner_pid == s->pid) {
						return TRUE;
					}
				}
				wchar_t name[16] = {};
				GetClassNameW(p_hwnd, name, 16);
				if (wcscmp(name, L"Engine") != 0) {
					return TRUE;
				}
				s->found = p_hwnd; // EnumWindows goes top to bottom; keep the last (oldest).
				return TRUE;
			},
			reinterpret_cast<LPARAM>(&search));
	return search.found;
}

int screen_at_desktop_point(int32_t p_x, int32_t p_y) {
	// The runtime's desktop rect is in physical pixels. Godot's own screen
	// positions are physical only if the process became per-monitor aware,
	// so the monitor is found here, in a per-monitor aware thread scope (as
	// the Unity plugin moves its window, displayxr-unity #266), and handed to
	// Godot by index: the enumeration order does not depend on DPI awareness.
	typedef HANDLE(WINAPI * SetThreadContextFn)(HANDLE);
	HMODULE user32 = GetModuleHandleW(L"user32.dll");
	auto set_thread_context = user32 ? (SetThreadContextFn)(void *)GetProcAddress(user32, "SetThreadDpiAwarenessContext") : nullptr;
	const HANDLE previous = set_thread_context ? set_thread_context(PER_MONITOR_AWARE_V2) : nullptr;

	struct Search {
		HMONITOR target;
		int index;
		int found;
	} search = { MonitorFromPoint(POINT{ (LONG)p_x, (LONG)p_y }, MONITOR_DEFAULTTONULL), 0, -1 };
	if (search.target) {
		EnumDisplayMonitors(
				nullptr, nullptr,
				[](HMONITOR p_monitor, HDC, LPRECT, LPARAM p_param) -> BOOL {
					Search *s = reinterpret_cast<Search *>(p_param);
					if (p_monitor == s->target) {
						s->found = s->index;
						return FALSE;
					}
					s->index++;
					return TRUE;
				},
				reinterpret_cast<LPARAM>(&search));
	}

	if (previous) {
		set_thread_context(previous);
	}
	return search.found;
}

void steer_runtime_to_adapter(uint64_t p_luid) {
	const char *NAME = "DXR_D3D_FORCE_GPU";
	if (GetEnvironmentVariableW(L"DXR_D3D_FORCE_GPU", nullptr, 0) > 0) {
		return; // set on purpose (a launcher, a developer): left alone
	}
	// The runtime counts adapters by IDXGIFactory1::EnumAdapters1 index.
	IDXGIFactory1 *factory = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory)) || !factory) {
		return;
	}
	int index = -1;
	int hardware = 0;
	IDXGIAdapter1 *adapter = nullptr;
	for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)) && adapter; i++) {
		DXGI_ADAPTER_DESC1 desc = {};
		if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
			hardware++;
			if (pack_luid(desc.AdapterLuid) == p_luid) {
				index = (int)i;
			}
		}
		adapter->Release();
		adapter = nullptr;
	}
	factory->Release();
	if (index < 0 || hardware < 2) {
		return; // one GPU: nothing to steer
	}

	char value[16];
	std::snprintf(value, sizeof(value), "%d", index);
	// The runtime reads it with getenv(), from its CRT's copy of the
	// environment, not the process block. It links the CRT dynamically, so
	// that copy is the shared UCRT's, which this extension's own _putenv_s
	// does not reach when it links the CRT statically (the godot-cpp default):
	// call the UCRT's. Also set the process environment, which a statically
	// linked runtime copies when it loads.
	SetEnvironmentVariableA(NAME, value);
	typedef int(__cdecl * PutenvFn)(const char *, const char *);
	HMODULE ucrt = LoadLibraryW(L"ucrtbase.dll");
	auto ucrt_putenv = ucrt ? (PutenvFn)(void *)GetProcAddress(ucrt, "_putenv_s") : nullptr;
	if (ucrt_putenv) {
		ucrt_putenv(NAME, value);
	}
	log_info("asked the runtime for Godot's GPU (", NAME, "=", value, ").");
}

std::string pictures_folder() {
	PWSTR path = nullptr;
	std::string out;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &path))) {
		out = to_utf8(path);
	}
	CoTaskMemFree(path);
	return out;
}

#else

bool make_process_per_monitor_dpi_aware() {
	return true;
}

void *find_game_window() {
	return nullptr;
}

#ifndef __APPLE__ // dxr_platform_cocoa.mm
int screen_at_desktop_point(int32_t, int32_t) {
	return -1;
}
#endif

void steer_runtime_to_adapter(uint64_t) {}

std::string pictures_folder() {
#ifdef __ANDROID__
	return std::string(); // the app's own user:// folder is used
#endif
	const char *xdg = std::getenv("XDG_PICTURES_DIR");
	if (xdg && *xdg) {
		return xdg;
	}
	const char *home = std::getenv("HOME");
	return home && *home ? std::string(home) + "/Pictures" : std::string();
}

#endif

#if defined(__linux__) && !defined(__ANDROID__)

void load_system_libstdcxx() {
	const char *off = std::getenv("DXR_GODOT_NO_LIBSTDCXX_PRELOAD");
	if (off && *off && std::string(off) != "0") {
		log_info("the system libstdc++ is not preloaded (DXR_GODOT_NO_LIBSTDCXX_PRELOAD).");
		return;
	}
	// RTLD_GLOBAL also makes a copy that is already loaded global (one from
	// LD_PRELOAD, or a Godot build that links libstdc++ dynamically). It stays
	// loaded for the life of the process.
	if (!dlopen("libstdc++.so.6", RTLD_NOW | RTLD_GLOBAL)) {
		const char *error = dlerror();
		log_warn("could not load the system libstdc++ (", error ? error : "no error text",
				"); if the game crashes while the runtime starts, run it with LD_PRELOAD=libstdc++.so.6.");
		return;
	}
	log_info("the system libstdc++ is loaded into the global scope, before the runtime.");
}

#else

void load_system_libstdcxx() {}

#endif

} // namespace dxr
