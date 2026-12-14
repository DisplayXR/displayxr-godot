// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// The math of DisplayXRAutoConvergence, ported from the Unity plugin's
// DisplayXRAutoConvergenceMath: which depth of the scene goes on the screen
// plane, how much stereo strength fits the comfort caps, and how both move
// over time. Pure C++, no Godot types.
//
// Nearness q = 1 / depth (1/m, world units), depth along the rig's forward
// axis. q = 0 is sky / the far plane; NaN is "not a sample" (masked out).
// Every value returned is metric; only the binning of the clump search uses
// the frame's own range. Disparity is a fraction of the view width, positive
// behind the screen plane: d = k * ipd_factor * (screen_q - q), with
// k = baseline / (2 tan(hfov / 2)). An estimate for sizing the caps, not the
// runtime's projection. Sample position: u 0 = left, v 0 = bottom.

#pragma once

#include <vector>

namespace dxr::auto_convergence {

// Histogram resolution of the clump search.
constexpr int BINS = 64;
// Eye separation the disparity estimate assumes, metres.
constexpr float NOMINAL_IPD_M = 0.063f;
// Comfort caps, degrees of on-glass disparity seen from the nominal viewing
// distance: about a third of the budget in front of the screen, two thirds
// behind.
constexpr float DEFAULT_FRONT_CAP_DEGREES = 0.6f;
constexpr float DEFAULT_BEHIND_CAP_DEGREES = 1.2f;
// Used when the display reports no geometry: a 15.6 inch panel at arm's length.
constexpr float FALLBACK_VIEWING_DISTANCE_M = 0.6f;
constexpr float FALLBACK_VIEW_WIDTH_M = 0.344f;

// Estimator tunables; the defaults are the panel-tuned values.
struct Params {
	float center_sigma = 0.35f; // centre prior, fraction of the view
	float bottom_damp = 0.5f; // weight at the bottom edge (1 at the top)
	float hist_smooth_bins = 1.5f;
	// Clumps in the far fraction of the frame's 2nd..98th percentile content
	// range are the far plateau (scenery, a back wall), never the subject.
	float far_exclude = 0.15f;
	float percentile = 80.0f; // centre-weighted percentile of nearness
	float blend = 0.5f; // screen q = blend * percentile + (1 - blend) * clump
	float peak_floor = 0.05f;
	float min_confidence = 0.06f;
	float min_valid_fraction = 0.03f;
	int min_valid_samples = 4;
	// Subject hysteresis: the clump followed (< 0 none) is kept unless another
	// scores switch_ratio times higher.
	float prefer_q = -1.0f;
	float prefer_window = 0.08f;
	float switch_ratio = 1.5f;
};

// One measurement.
struct Estimate {
	bool valid = false; // false: hold the last value
	float screen_q = 0.0f;
	float percentile_q = 0.0f;
	float clump_q = -1.0f; // < 0: none
	// 98th / 2nd unweighted percentile of nearness (sky counts): what the
	// front / behind caps are sized for.
	float near_q = 0.0f;
	float far_q = 0.0f;
	float confidence = 0.0f;
	int samples = 0; // not masked
	int valid_samples = 0; // of those, with real depth
};

// Scratch buffers, allocated once: the estimator itself never allocates.
class Workspace {
public:
	explicit Workspace(int p_capacity);
	int capacity() const { return (int)q.size(); }

	std::vector<float> q;
	std::vector<float> w;
	double counts[BINS] = {};
	double sum_q[BINS] = {};
	double smooth[BINS] = {};
};

// The screen plane for one set of samples. p_histogram_max_q: the nearest
// nearness the clump search tells apart (1 / the minimum convergence
// distance). Returns r_estimate.valid.
bool estimate_screen_plane(const float *p_q, const float *p_u, const float *p_v, int p_count, float p_histogram_max_q,
		const Params &p_params, Workspace &r_workspace, Estimate &r_estimate);

// k: disparity (view widths) per unit of nearness difference at strength 1.
float disparity_scale(float p_baseline, float p_tan_half_horizontal_fov);
float disparity(float p_k, float p_ipd_factor, float p_screen_q, float p_q);
// A cap given as an angle at the (nominal) viewing distance -> view widths.
float cap_fraction_from_degrees(float p_degrees, float p_viewing_distance_m, float p_view_width_m);
// The largest strength that keeps near_q / far_q inside the caps, never above
// p_authored: it only ever reduces stereo.
float strength_for_caps(float p_k, float p_authored, float p_screen_q, float p_near_q, float p_far_q, float p_cap_front, float p_cap_behind);

// The delivered stereo strength: a cap pushes it down at once; it comes back
// only gradually (a critically damped spring from rest). It never exceeds the
// authored value or the bound. While no cap bites, a change of the authored
// value itself (an app's slider) is followed directly.
struct StrengthGovernor {
	float x = 0.0f; // delivered strength
	float v = 0.0f; // its rate (1/s)

	void reset(float p_authored);
	// p_bound: the largest strength the caps allow at the convergence
	// delivered this frame (NaN or above p_authored: no cap biting).
	float step(float p_dt, float p_tau, float p_authored, float p_bound);

private:
	float last_authored = 0.0f;
};

// Median of the last three measurements, a dead band, and a critically
// damped spring (exact integration). The first measurement and the one after
// snap_next() are followed with a short time constant (a ramp of a few
// frames, never a one-frame snap), and the velocity is dropped when that
// fast phase hands over to the slow spring.
struct Follower {
	bool have = false; // a first measurement was taken
	float x = 0.0f; // delivered value
	float v = 0.0f; // its rate (1/s)
	float target = 0.0f;
	bool fast = false;

	void reset(float p_start);
	void snap_next() { snap_pending = true; }
	// One valid measurement (no call = hold).
	void measure(float p_value, float p_deadband);
	float step(float p_dt, float p_tau, float p_tau_fast = 0.06f, float p_fast_max_seconds = 0.4f);

private:
	float m0 = 0.0f, m1 = 0.0f, m2 = 0.0f;
	int n_med = 0;
	int med_next = 0;
	bool snap_pending = false;
	float fast_time = 0.0f;
	float fast_span = 0.0f;
};

} // namespace dxr::auto_convergence
