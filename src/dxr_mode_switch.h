// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The smooth 2D <-> 3D switch: the sequence the DisplayXR test apps and the
// Unity plugin (DisplayXRModeSwitch) share, as a pure state machine. It owns
// the asymmetry that hand-made ramps get wrong:
//
//   3D -> 2D  the disparity ramps to 0 first, then the rendering mode is
//             requested, so 2D starts on content that is already flat;
//   2D -> 3D  the rendering mode is requested first (the first 3D frame is
//             flat), then the disparity ramps up.
//
// The output is a factor on the rig's ipd and parallax (1 = the rig's own
// values; 0 = one eye at the canvas centre, so the views do not move when the
// mode changes). Driven by real time, and retargetable mid-ramp: a 3D -> 2D
// that has not fired yet turns back without ever switching.

#pragma once

namespace dxr {

class ModeSwitch {
public:
	enum Easing {
		EASING_LINEAR,
		EASING_SMOOTH_STEP,
		EASING_EASE_OUT_CUBIC,
	};

	// p_seconds <= 0: instant (the request fires on the next update).
	void configure(float p_seconds, Easing p_easing = EASING_SMOOTH_STEP);
	float get_seconds() const { return duration; }

	// Starts, or retargets, a switch to p_to_3d. p_current_3d: the mode in
	// effect now (or already requested).
	void request(bool p_to_3d, bool p_current_3d);
	// Advances by p_delta seconds and returns the ipd factor for this frame.
	// r_fire is true on exactly one update: request the rendering mode then.
	float update(float p_delta, bool &r_fire);
	// Sets the factor at once, with no switch running (e.g. 0 for a 2D mode
	// the app did not ask for).
	void snap(float p_factor);
	void reset();

	bool is_active() const { return phase != PHASE_IDLE; }
	bool get_target_3d() const { return target_3d; }
	float get_factor() const { return current; }

private:
	enum Phase {
		PHASE_IDLE,
		PHASE_RAMP_DOWN_THEN_FIRE,
		PHASE_FIRE_THEN_RAMP_UP,
	};

	float ease(float p_t) const;

	Phase phase = PHASE_IDLE;
	Easing easing = EASING_SMOOTH_STEP;
	float duration = 0.18f;
	bool target_3d = true;
	bool fire_pending = false; // fire then ramp: on the next update
	bool fire_at_end = false; // ramp then fire: when the ramp lands
	float from = 1.0f;
	float to = 1.0f;
	float current = 1.0f;
	float t = 1.0f; // progress, 1 = landed
};

} // namespace dxr
