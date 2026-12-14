// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The macOS side of dxr_platform.h (the rest of it is in dxr_platform.cpp).

#include "dxr_platform.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

namespace dxr {

int screen_at_desktop_point(int32_t p_x, int32_t p_y) {
	// The runtime's desktop rect is in CoreGraphics' global display space
	// (points, top-left origin at the main display), the space of
	// CGDisplayBounds. Godot counts screens in [NSScreen screens] order.
	@autoreleasepool {
		NSArray *screens = [NSScreen screens];
		const CGPoint point = CGPointMake(p_x, p_y);
		for (NSUInteger i = 0; i < [screens count]; i++) {
			NSNumber *number = [[[screens objectAtIndex:i] deviceDescription] objectForKey:@"NSScreenNumber"];
			if (number && CGRectContainsPoint(CGDisplayBounds((CGDirectDisplayID)[number unsignedIntValue]), point)) {
				return (int)i;
			}
		}
	}
	return -1;
}

} // namespace dxr
