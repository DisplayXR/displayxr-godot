// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The child view on macOS, for XR_DXR_cocoa_window_binding.
//
// A layer-hosting NSView with its own CAMetalLayer, added over the content
// view of Godot's window (as the Unity plugin does). The runtime presents
// into that layer; Godot keeps presenting into its content view's layer
// underneath. hitTest: returns nil, so the mouse goes to Godot's view, and
// the view never becomes first responder, so the keyboard stays with Godot.
// It follows the content view's size through its autoresizing mask.
//
// AppKit is used on the main thread only: OpenXR session creation and the
// frame hooks run there (DisplayXR refuses Godot's separate render thread).
// Built without ARC (manual retain and release).

#if defined(__APPLE__)

#include "dxr_overlay_window.h"

#include "dxr_common.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

@interface DisplayXRGodotOverlayView : NSView
@end

@implementation DisplayXRGodotOverlayView

- (NSView *)hitTest:(NSPoint)point {
	return nil; // the mouse goes to Godot's content view
}

- (BOOL)acceptsFirstResponder {
	return NO;
}

@end

namespace dxr {

namespace {

// Godot's main window: the window whose content view is Godot's, else the
// main or key window. At session creation it is usually Godot's only window.
NSWindow *find_godot_window() {
	NSApplication *app = [NSApplication sharedApplication];
	Class godot_view = NSClassFromString(@"GodotContentView"); // nil matches nothing
	for (NSWindow *candidate in [app windows]) {
		NSView *content = [candidate contentView];
		if (content && godot_view && [content isKindOfClass:godot_view]) {
			return candidate;
		}
	}
	NSWindow *found = [app mainWindow];
	return found ? found : [app keyWindow];
}

} // namespace

bool OverlayWindow::create(void *p_parent) {
	destroy();
	@autoreleasepool {
		NSWindow *game = (__bridge NSWindow *)p_parent;
		NSView *content = game ? [game contentView] : nil;
		if (!content) {
			return false;
		}
		DisplayXRGodotOverlayView *view = [[DisplayXRGodotOverlayView alloc] initWithFrame:[content bounds]];
		if (!view) {
			log_error("could not create the overlay view.");
			return false;
		}
		// Layer-hosting: the CAMetalLayer goes in before wantsLayer, so the
		// runtime takes it as it is.
		[view setLayer:[CAMetalLayer layer]];
		[view setWantsLayer:YES];
		[view setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
		[content addSubview:view positioned:NSWindowAbove relativeTo:nil];
		window = (uintptr_t)(__bridge void *)view; // the alloc's reference, released in destroy()
		const NSRect pixels = [view convertRectToBacking:[view bounds]];
		log_info("overlay view ", (int64_t)pixels.size.width, "x", (int64_t)pixels.size.height, " in the game window.");
	}
	return true;
}

bool OverlayWindow::create_in_game_window() {
	NSWindow *game = find_godot_window();
	if (!game) {
		log_warn("could not find the game window.");
		return false;
	}
	return create((__bridge void *)game);
}

void OverlayWindow::show() {
	if (window) {
		[(__bridge NSView *)(void *)window setHidden:NO];
	}
}

void OverlayWindow::hide() {
	if (window) {
		[(__bridge NSView *)(void *)window setHidden:YES];
	}
}

void OverlayWindow::destroy() {
	if (window) {
		@autoreleasepool {
			NSView *view = (__bridge NSView *)(void *)window;
			[view removeFromSuperview];
			[view release];
		}
	}
	window = 0;
	parent = 0;
}

void OverlayWindow::sync_to_parent(int32_t &r_width, int32_t &r_height) {
	r_width = 0;
	r_height = 0;
	if (!window) {
		return;
	}
	// The window is asked from the view (not kept): it is nil once the view
	// is out of the window.
	NSView *view = (__bridge NSView *)(void *)window;
	NSWindow *game = [view window];
	if (!game || [game isMiniaturized]) {
		return;
	}
	const NSRect pixels = [view convertRectToBacking:[view bounds]];
	r_width = (int32_t)pixels.size.width;
	r_height = (int32_t)pixels.size.height;
}

} // namespace dxr

#endif // __APPLE__
