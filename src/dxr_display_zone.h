// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// A 3D display zone (XR_DXR_display_zones): the 3D views fill one rect of the
// window, and the rest of the window shows only 2D layers (Local2D and
// window-space layers).
//
// Godot renders one XR viewport, so this is one zone: the primary. More zones
// would need a projection layer (and so a viewport, a swapchain and a rig)
// per zone, and a zones frame needs every projection layer to carry a zone.
// The same XrDisplayZoneDXR goes in front of the rig on each xrLocateViews of
// the frame and on the projection layer, as the extension asks.

#pragma once

#include "dxr_session.h"

#include <openxr/XR_DXR_display_zones.h>

namespace dxr {

// XrDisplayZoneFeatherDXR came with XR_DXR_display_zones spec 3.
constexpr uint32_t DISPLAY_ZONES_FEATHER_SPEC = 3;

class DisplayZone {
public:
	// Session created. p_spec: XR_DXR_display_zones' version on the instance
	// (with XR_DXR_local_3d_zone and XR_DXR_view_rig); 0 = off.
	void attach(const Session &p_session, uint32_t p_spec);
	void detach();

	// The extension is on and the runtime has not said it takes no zones.
	bool is_available() const { return enabled && capable != 0; }

	// This frame's zone, in client-window pixels of the window the runtime
	// presents into. An empty rect: no zone.
	void set(const XrRect2Di &p_rect, float p_feather_px);
	bool is_active() const { return active; }
	const XrRect2Di &get_rect() const { return zone_rect; }

	// The window layout with the zone's per-view size, from the runtime.
	ViewLayout view_layout(const ViewLayout &p_window) const;

	// Puts r_zone (the caller's, one per locate call) in front of p_next.
	// Returns p_next without a zone.
	const void *chain_locate(XrDisplayZoneDXR &r_zone, const void *p_next) const;
	// The projection layer's zone (and feather) in front of p_next.
	const void *chain_submit(const void *p_next);

private:
	// Asked at the first zone, like the Unity plugin: the session runs then.
	void query_capabilities();
	void update_view_size();

	const Session *session = nullptr;
	bool enabled = false;
	bool feather_supported = false; // XrDisplayZoneFeatherDXR: spec 3
	int capable = -1; // -1 not asked yet
	PFN_xrGetDisplayZoneCapabilitiesDXR xrGetDisplayZoneCapabilitiesDXR_ = nullptr;
	PFN_xrGetDisplayZoneRecommendedViewSizeDXR xrGetDisplayZoneRecommendedViewSizeDXR_ = nullptr;

	bool active = false;
	XrRect2Di zone_rect = {};
	float feather_px = 0.0f;

	// The runtime's view size for zone_rect, asked again when the rect or
	// the display mode changes.
	XrExtent2Di view_size = {};
	XrRect2Di sized_rect = {};
	uint32_t sized_generation = UINT32_MAX;
	int32_t sized_mode = -1;

	XrDisplayZoneDXR submit_zone = {};
	XrDisplayZoneFeatherDXR submit_feather = {};
};

} // namespace dxr
