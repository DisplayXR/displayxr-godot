// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Waiting for Godot's Metal command queue (macOS), for dxr::wait_gpu_idle().
// Built without ARC, as the other .mm files.

#include "dxr_window_layers.h"

#import <Metal/Metal.h>

namespace dxr {

void wait_metal_queue_idle(void *p_queue) {
	if (!p_queue) {
		return;
	}
	@autoreleasepool {
		// Godot 4.8's Metal driver hands out an MTLCommandQueue. A later
		// driver's queue (Metal 4) may not make command buffers this way:
		// no wait then, rather than an unrecognized selector, said once.
		if (![(id)p_queue respondsToSelector:@selector(commandBuffer)]) {
			static bool warned = false;
			if (!warned) {
				warned = true;
				log_warn("Godot's Metal command queue makes no command buffers (a newer Metal driver?), so the window UI layers are destroyed without waiting for the GPU.");
			}
			return;
		}
		id<MTLCommandQueue> queue = (id<MTLCommandQueue>)p_queue;
		// A queue runs its command buffers in the order they were committed:
		// an empty one committed now completes after all of Godot's.
		id<MTLCommandBuffer> buffer = [queue commandBuffer];
		[buffer commit];
		[buffer waitUntilCompleted];
	}
}

} // namespace dxr
