// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Window-space UI layers (XrCompositionLayerWindowSpaceDXR) and Local2D
// layers (XrCompositionLayerLocal2DDXR).
//
// Each DisplayXRWindowUI renders its canvas into a viewport of its own. Every
// frame, after Godot has drawn, that viewport's texture is copied into an
// OpenXR swapchain of the same size, and the runtime composites the image
// over the 3D views, across the whole window, at the node's disparity.
// A DisplayXRLocal2D does the same for a rect of the window: the runtime
// composites it flat, after the weave, where a display that can switch part
// of its lens is 2D.
//
// The swapchains are made here with plain OpenXR calls on the active session
// (the plugin's own, or Godot's OpenXR module's), so their images can be
// copy targets: a GPU copy on Godot's RenderingDevice (D3D12, Vulkan), or
// a framebuffer blit on the Compatibility renderer (see copy_from()).

#pragma once

#include "dxr_common.h"

#include <openxr/XR_DXR_local_3d_zone.h>

#include <godot_cpp/variant/rect2i.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/vector2i.hpp>

#include <functional>
#include <memory>
#include <vector>

namespace dxr {

class Session;

enum class GraphicsApi {
	D3D12,
	VULKAN,
	OPENGL,
	METAL,
};

// A swapchain Godot can copy a texture into.
class LayerSwapchain {
public:
	virtual ~LayerSwapchain() = default;

	// Acquires and waits for the next image.
	virtual bool acquire() = 0;
	// Copies p_texture (a RenderingServer texture of the swapchain's size)
	// into the acquired image, on the render thread's command stream.
	// p_bottom_up: OpenGL only, the image is read with its first row at the
	// bottom, so the copy flips the rows (Godot keeps a viewport's top row
	// first). The runtime reads an OpenGL Local2D image so, as OpenXR has it
	// for OpenGL images, but a window-space one top row first.
	virtual bool copy_from(const godot::RID &p_texture, bool p_bottom_up) = 0;
	virtual void release() = 0;
	virtual XrSwapchain get_handle() const = 0;
};

// Makes a swapchain of the given size, or returns nullptr.
using LayerSwapchainFactory = std::function<std::unique_ptr<LayerSwapchain>(uint32_t p_width, uint32_t p_height)>;

// A one-layer 8-bit RGBA swapchain on p_session for Godot's graphics API.
std::unique_ptr<LayerSwapchain> make_layer_swapchain(const Session &p_session, GraphicsApi p_api, uint32_t p_width, uint32_t p_height);

// Blocks until the GPU has run everything Godot submitted on its rendering
// device (or GL context), so layer swapchain images can be destroyed: their
// last copy may still be in flight. Does nothing where it cannot wait.
void wait_gpu_idle(GraphicsApi p_api);
#ifdef __APPLE__
// An id<MTLCommandQueue> (dxr_gpu_wait_metal.mm).
void wait_metal_queue_idle(void *p_queue);
#endif

// What a DisplayXRWindowUI (or DisplayXRLocal2D) hands over each frame.
struct WindowLayerSource {
	enum Kind {
		WINDOW_SPACE, // over the 3D views, across the window, at a disparity
		LOCAL_2D, // flat, after the weave, at a rect (XR_DXR_local_3d_zone)
	};
	uint64_t id = 0; // the node's instance id
	Kind kind = WINDOW_SPACE;
	godot::RID texture; // RenderingServer texture of its viewport
	godot::Vector2i size;
	float disparity = 0.0f; // fraction of the window width; 0 = screen depth
	godot::Rect2i rect; // LOCAL_2D: where, in client-window pixels
	int order = 0; // its canvas layer: higher draws on top
};


class WindowLayers {
public:
	void set_factory(LayerSwapchainFactory p_factory) { factory = std::move(p_factory); }
	bool has_factory() const { return (bool)factory; }

	// Render thread, after Godot has drawn the frame: a swapchain per source
	// (made or remade at the source's size), the source copied into it. The
	// images stay acquired until release(). Once a frame: Godot calls the
	// post-draw hooks once per XR viewport, and later calls change nothing.
	void render(const std::vector<WindowLayerSource> &p_sources);
	// Releases the images render() acquired. Before xrEndFrame.
	void release();
	// Forgets last frame's layers; call when a frame starts, so a frame that
	// does not reach render() submits none.
	void begin_frame() {
		submitted.clear();
		rendered = false;
	}

	// The layers render() filled this frame, bottom first: Local2D layers,
	// then window-space layers (the runtime's order after the projection).
	uint32_t get_count() const { return (uint32_t)submitted.size(); }
	const XrCompositionLayerBaseHeader *const *get_layers() const { return submitted.data(); }

	// Drops every swapchain. The caller makes sure the GPU is done with them.
	void clear();

private:
	struct Layer {
		uint64_t id = 0;
		godot::Vector2i size;
		std::unique_ptr<LayerSwapchain> swapchain;
		bool acquired = false;
		bool failed = false; // no swapchain could be made at this size
		XrCompositionLayerWindowSpaceDXR info = {};
		XrCompositionLayerLocal2DDXR local_2d = {};
	};
	struct Retired {
		std::unique_ptr<LayerSwapchain> swapchain;
		uint32_t frames = 0;
	};
	// Frames a replaced swapchain is kept, so frames still in flight on the
	// GPU never write to a destroyed image.
	static constexpr uint32_t RETIRE_FRAMES = 4;

	static bool is_drawable(const WindowLayerSource &p_source);
	// The acquire, copy and fill of one kind of layer.
	void render_kind(const std::vector<WindowLayerSource> &p_sources, WindowLayerSource::Kind p_kind);
	Layer *find(uint64_t p_id);
	// A layer for the source, with a swapchain of its size (none if that
	// failed).
	void find_or_make(const WindowLayerSource &p_source);
	void retire(std::unique_ptr<LayerSwapchain> p_swapchain);

	LayerSwapchainFactory factory;
	std::vector<Layer> layers;
	std::vector<Retired> retired;
	std::vector<const XrCompositionLayerBaseHeader *> submitted;
	bool rendered = false; // render() ran since begin_frame() or release()
};

} // namespace dxr
