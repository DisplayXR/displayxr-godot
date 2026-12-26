// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#ifdef _WIN32

#include "dxr_overlay_window.h"

#include "dxr_common.h"
#include "dxr_platform.h"

#include "dxr_d3d12.h"

namespace dxr {

namespace {

const wchar_t *OVERLAY_CLASS = L"DisplayXRGodotOverlay";
bool class_registered = false;

LRESULT CALLBACK overlay_proc(HWND p_hwnd, UINT p_msg, WPARAM p_wparam, LPARAM p_lparam) {
	switch (p_msg) {
		case WM_NCHITTEST:
			// Let the real mouse fall through to the game window (same thread).
			return HTTRANSPARENT;
		case WM_ERASEBKGND:
			// The runtime paints every pixel.
			return 1;
		case WM_MOUSEMOVE:
		case WM_LBUTTONDOWN:
		case WM_LBUTTONUP:
		case WM_LBUTTONDBLCLK:
		case WM_RBUTTONDOWN:
		case WM_RBUTTONUP:
		case WM_RBUTTONDBLCLK:
		case WM_MBUTTONDOWN:
		case WM_MBUTTONUP:
		case WM_MBUTTONDBLCLK:
		case WM_XBUTTONDOWN:
		case WM_XBUTTONUP: {
			// Input the runtime posts to the bound window (for example under
			// the DisplayXR shell) goes to Godot's window, in its client
			// coordinates.
			HWND parent = GetParent(p_hwnd);
			if (parent) {
				POINT pt = { (LONG)(short)LOWORD(p_lparam), (LONG)(short)HIWORD(p_lparam) };
				MapWindowPoints(p_hwnd, parent, &pt, 1);
				PostMessageW(parent, p_msg, p_wparam, MAKELPARAM((WORD)(short)pt.x, (WORD)(short)pt.y));
				return 0;
			}
		} break;
		case WM_KEYDOWN:
		case WM_KEYUP:
		case WM_SYSKEYDOWN:
		case WM_SYSKEYUP:
		case WM_CHAR:
		case WM_SYSCHAR:
		case WM_MOUSEWHEEL:
		case WM_MOUSEHWHEEL: {
			// Keys, and the wheel (screen coordinates), pass on unchanged.
			HWND parent = GetParent(p_hwnd);
			if (parent) {
				PostMessageW(parent, p_msg, p_wparam, p_lparam);
				return 0;
			}
		} break;
		default:
			break;
	}
	return DefWindowProcW(p_hwnd, p_msg, p_wparam, p_lparam);
}

bool register_class() {
	if (class_registered) {
		return true;
	}
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = overlay_proc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = OVERLAY_CLASS;
	wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
	if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
		return false;
	}
	class_registered = true;
	return true;
}

// The part of the parent's client area the overlay covers, in client
// coordinates. Godot's borderless fullscreen makes the window 2 px larger than
// the monitor (so Windows does not switch it to exclusive fullscreen); the
// part off the monitor is not shown, and the runtime must not weave for it.
// So when the client area covers its whole monitor, the overlay covers just
// the monitor. Otherwise it covers the whole client area.
RECT overlay_rect(HWND p_parent) {
	RECT client = {};
	GetClientRect(p_parent, &client);
	POINT origin = { 0, 0 };
	ClientToScreen(p_parent, &origin);

	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	HMONITOR monitor = MonitorFromWindow(p_parent, MONITOR_DEFAULTTONEAREST);
	if (monitor && GetMonitorInfoW(monitor, &mi)) {
		const RECT &m = mi.rcMonitor;
		const LONG left = origin.x;
		const LONG top = origin.y;
		const LONG right = origin.x + client.right;
		const LONG bottom = origin.y + client.bottom;
		if (left <= m.left && top <= m.top && right >= m.right && bottom >= m.bottom) {
			RECT r = { m.left - origin.x, m.top - origin.y, m.right - origin.x, m.bottom - origin.y };
			return r;
		}
	}
	return client;
}

// The runtime decides whether anybody sees the window (it drops the lens and
// stops presenting when nobody does) on the window events of top-level
// windows, and otherwise twice a second. A child's show or hide is not one of
// them, so its top-level window reports it. Without that the lens and the
// picture follow up to 0.5 s late.
void announce_child(HWND p_child) {
	if (HWND root = GetAncestor(p_child, GA_ROOT)) {
		NotifyWinEvent(EVENT_OBJECT_SHOW, root, OBJID_WINDOW, CHILDID_SELF);
	}
}

} // namespace

bool OverlayWindow::create(void *p_parent_hwnd) {
	destroy();
	if (!p_parent_hwnd || !register_class()) {
		return false;
	}
	const RECT rc = overlay_rect((HWND)p_parent_hwnd);
	const int w = rc.right - rc.left;
	const int h = rc.bottom - rc.top;
	HWND child = CreateWindowExW(0, OVERLAY_CLASS, L"DisplayXR", WS_CHILD | WS_CLIPSIBLINGS,
			rc.left, rc.top, w, h, (HWND)p_parent_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!child) {
		log_error("could not create the overlay window (error ", (int64_t)GetLastError(), ")");
		return false;
	}
	window = (uintptr_t)child;
	parent = (uintptr_t)p_parent_hwnd;
	log_info("overlay window ", (int64_t)w, "x", (int64_t)h, " at (", (int64_t)rc.left, ", ", (int64_t)rc.top, ") in the game window");
	return true;
}

bool OverlayWindow::create_in_game_window() {
	void *game_hwnd = find_game_window();
	if (!game_hwnd) {
		log_warn("could not find the game window.");
		return false;
	}
	return create(game_hwnd);
}

void OverlayWindow::show() {
	if (window) {
		uncover();
		ShowWindow((HWND)window, SW_SHOWNA);
		announce_child((HWND)window);
	}
}

bool OverlayWindow::show_covered() {
	if (!window) {
		return false;
	}
	SetWindowRgn((HWND)window, CreateRectRgn(0, 0, 0, 0), FALSE); // takes the region
	ShowWindow((HWND)window, SW_SHOWNA);
	announce_child((HWND)window);
	return true;
}

void OverlayWindow::uncover() {
	if (window) {
		SetWindowRgn((HWND)window, nullptr, TRUE);
	}
}

void OverlayWindow::hide() {
	if (window) {
		ShowWindow((HWND)window, SW_HIDE);
		announce_child((HWND)window);
	}
}

void OverlayWindow::destroy() {
	if (window) {
		DestroyWindow((HWND)window);
		window = 0;
	}
	parent = 0;
}

void OverlayWindow::sync_to_parent(int32_t &r_width, int32_t &r_height) {
	r_width = 0;
	r_height = 0;
	if (!window || !parent) {
		return;
	}
	if (IsIconic((HWND)parent)) {
		return;
	}
	const RECT want = overlay_rect((HWND)parent);
	r_width = want.right - want.left;
	r_height = want.bottom - want.top;
	if (r_width <= 0 || r_height <= 0) {
		r_width = 0;
		r_height = 0;
		return;
	}

	RECT have = {};
	GetWindowRect((HWND)window, &have);
	MapWindowPoints(HWND_DESKTOP, (HWND)parent, (POINT *)&have, 2);
	if (have.left != want.left || have.top != want.top || have.right != want.right || have.bottom != want.bottom) {
		SetWindowPos((HWND)window, nullptr, want.left, want.top, r_width, r_height, SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

} // namespace dxr

#endif // _WIN32
