// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0

#include "dxr_mode_switch.h"

namespace dxr {

void ModeSwitch::configure(float p_seconds, Easing p_easing) {
	duration = p_seconds > 0.0f ? p_seconds : 0.0f;
	easing = p_easing;
}

float ModeSwitch::ease(float p_t) const {
	if (p_t <= 0.0f) {
		return 0.0f;
	}
	if (p_t >= 1.0f) {
		return 1.0f;
	}
	switch (easing) {
		case EASING_LINEAR:
			return p_t;
		case EASING_EASE_OUT_CUBIC: {
			const float u = 1.0f - p_t;
			return 1.0f - u * u * u;
		}
		default:
			return p_t * p_t * (3.0f - 2.0f * p_t); // smoothstep
	}
}

void ModeSwitch::request(bool p_to_3d, bool p_current_3d) {
	target_3d = p_to_3d;
	from = current;
	if (!p_to_3d && p_current_3d) {
		// 3D -> 2D: flatten first; the request waits for the ramp to land.
		phase = PHASE_RAMP_DOWN_THEN_FIRE;
		to = 0.0f;
		fire_at_end = true;
		fire_pending = false;
	} else if (p_to_3d && !p_current_3d) {
		// 2D -> 3D: switch now, flat, then ease the disparity in.
		phase = PHASE_FIRE_THEN_RAMP_UP;
		from = 0.0f;
		to = 1.0f;
		fire_pending = true;
		fire_at_end = false;
	} else {
		// Already in that mode (or turning back from a 3D -> 2D that has not
		// fired): no request; the disparity returns to the rig's in 3D.
		phase = PHASE_FIRE_THEN_RAMP_UP;
		to = p_to_3d ? 1.0f : current;
		fire_pending = false;
		fire_at_end = false;
	}
	t = duration > 0.0f ? 0.0f : 1.0f;
	current = from;
}

float ModeSwitch::update(float p_delta, bool &r_fire) {
	r_fire = false;
	if (phase == PHASE_IDLE) {
		return current;
	}
	if (t < 1.0f && duration > 0.0f) {
		t += p_delta / duration;
		if (t > 1.0f) {
			t = 1.0f;
		}
	} else {
		t = 1.0f;
	}
	current = from + (to - from) * ease(t);

	if (phase == PHASE_FIRE_THEN_RAMP_UP) {
		if (fire_pending) {
			fire_pending = false;
			r_fire = true;
		}
		if (t >= 1.0f) {
			phase = PHASE_IDLE;
		}
	} else if (t >= 1.0f) {
		if (fire_at_end) {
			fire_at_end = false;
			r_fire = true;
		}
		phase = PHASE_IDLE;
	}
	return current;
}

void ModeSwitch::snap(float p_factor) {
	phase = PHASE_IDLE;
	fire_pending = false;
	fire_at_end = false;
	from = to = current = p_factor;
	t = 1.0f;
}

void ModeSwitch::reset() {
	// A new session starts in 3D.
	target_3d = true;
	snap(1.0f);
}

} // namespace dxr
