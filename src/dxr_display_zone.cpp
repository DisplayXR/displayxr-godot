// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_display_zone.h"

namespace dxr {

namespace {

bool same_rect(const XrRect2Di &p_a, const XrRect2Di &p_b) {
	return p_a.offset.x == p_b.offset.x && p_a.offset.y == p_b.offset.y && p_a.extent.width == p_b.extent.width &&
			p_a.extent.height == p_b.extent.height;
}

} // namespace

void DisplayZone::attach(const Session &p_session, uint32_t p_spec) {
	detach();
	if (p_spec == 0 || p_session.get_session() == XR_NULL_HANDLE) {
		return;
	}
	session = &p_session;
	enabled = true;
	feather_supported = p_spec >= DISPLAY_ZONES_FEATHER_SPEC;
	xrGetDisplayZoneCapabilitiesDXR_ = reinterpret_cast<PFN_xrGetDisplayZoneCapabilitiesDXR>(p_session.get_function("xrGetDisplayZoneCapabilitiesDXR"));
	xrGetDisplayZoneRecommendedViewSizeDXR_ = reinterpret_cast<PFN_xrGetDisplayZoneRecommendedViewSizeDXR>(
			p_session.get_function("xrGetDisplayZoneRecommendedViewSizeDXR"));
}

void DisplayZone::query_capabilities() {
	XrDisplayZoneCapabilitiesDXR caps = { XR_TYPE_DISPLAY_ZONE_CAPABILITIES_DXR };
	const XrResult result = xrGetDisplayZoneCapabilitiesDXR_ ? xrGetDisplayZoneCapabilitiesDXR_(session->get_session(), &caps) : XR_ERROR_FUNCTION_UNSUPPORTED;
	capable = XR_SUCCEEDED(result) && caps.supported == XR_TRUE && caps.maxZones3D >= 1 ? 1 : 0;
	if (capable == 0) {
		log_warn("the runtime takes no display zone here (", XR_SUCCEEDED(result) ? godot::String("not supported") : xr_str(result), "); the 3D view fills the window.");
	}
}

void DisplayZone::detach() {
	session = nullptr;
	enabled = false;
	feather_supported = false;
	capable = -1;
	xrGetDisplayZoneCapabilitiesDXR_ = nullptr;
	xrGetDisplayZoneRecommendedViewSizeDXR_ = nullptr;
	active = false;
	zone_rect = {};
	view_size = {};
	sized_rect = {};
	sized_generation = UINT32_MAX;
	sized_mode = -1;
}

void DisplayZone::set(const XrRect2Di &p_rect, float p_feather_px) {
	active = false;
	if (!enabled || p_rect.extent.width <= 0 || p_rect.extent.height <= 0 || !session->is_session_running()) {
		return;
	}
	if (capable < 0) {
		query_capabilities();
	}
	if (capable == 0) {
		return;
	}
	active = true;
	zone_rect = p_rect;
	feather_px = p_feather_px > 0.0f ? p_feather_px : 0.0f;
	update_view_size();
}

void DisplayZone::update_view_size() {
	const RenderingMode *mode = session->get_active_mode();
	const int32_t mode_index = mode ? (int32_t)mode->index : -1;
	if (same_rect(zone_rect, sized_rect) && sized_generation == session->get_info_generation() && sized_mode == mode_index) {
		return;
	}
	sized_rect = zone_rect;
	sized_generation = session->get_info_generation();
	sized_mode = mode_index;
	view_size = {};
	if (xrGetDisplayZoneRecommendedViewSizeDXR_) {
		const XrResult result = xrGetDisplayZoneRecommendedViewSizeDXR_(session->get_session(), &zone_rect, &view_size);
		if (XR_FAILED(result)) {
			view_size = {};
		}
	}
}

ViewLayout DisplayZone::view_layout(const ViewLayout &p_window) const {
	if (!active) {
		return p_window;
	}
	ViewLayout layout = p_window;
	if (view_size.width > 0 && view_size.height > 0) {
		layout.width = view_size.width;
		layout.height = view_size.height;
	} else {
		// No answer: the zone x the mode's view scale, as for the window.
		layout = session->layout_for_window(zone_rect.extent.width, zone_rect.extent.height);
	}
	return layout;
}

const void *DisplayZone::chain_locate(XrDisplayZoneDXR &r_zone, const void *p_next) const {
	if (!active) {
		return p_next;
	}
	r_zone = { XR_TYPE_DISPLAY_ZONE_DXR };
	r_zone.next = p_next;
	r_zone.zoneId = 0;
	r_zone.rect = zone_rect;
	return &r_zone;
}

const void *DisplayZone::chain_submit(const void *p_next) {
	if (!active) {
		return p_next;
	}
	// The feather is read at submit only (spec 3); without it the edge is hard.
	const void *zone_next = p_next;
	if (feather_px > 0.0f && feather_supported) {
		submit_feather = { XR_TYPE_DISPLAY_ZONE_FEATHER_DXR };
		submit_feather.next = p_next;
		submit_feather.radiusPx = feather_px;
		zone_next = &submit_feather;
	}
	submit_zone = { XR_TYPE_DISPLAY_ZONE_DXR };
	submit_zone.next = zone_next;
	submit_zone.zoneId = 0;
	submit_zone.rect = zone_rect;
	return &submit_zone;
}

} // namespace dxr
