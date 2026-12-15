// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_platform.h"

#include "dxr_common.h"

#include <godot_cpp/classes/project_settings.hpp>

#include <cstdio>
#include <vector>

#ifdef _WIN32
#include "dxr_d3d12.h"
#include <dxgi.h>
#include <shellapi.h>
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

#else

std::vector<std::string> process_arguments() {
	return std::vector<std::string>();
}

#endif

} // namespace

std::string command_line_value(const char *p_option) {
	const std::vector<std::string> args = process_arguments();
	std::string value;
	for (size_t i = 0; i + 1 < args.size(); i++) {
		if (args[i] == "--") {
			break; // the game's own arguments follow
		}
		if (args[i] == p_option) {
			value = args[i + 1];
		}
	}
	return value;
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

#else

int screen_at_desktop_point(int32_t, int32_t) {
	return -1;
}

void steer_runtime_to_adapter(uint64_t) {}

#endif

} // namespace dxr
