// Copyright 2026, The DisplayXR Project
// SPDX-License-Identifier: Apache-2.0
//
// Ported line by line from the Unity plugin's DisplayXRAutoConvergenceMath
// (same float / double steps), so both plugins place the screen plane alike.

#include "dxr_auto_convergence_math.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace dxr::auto_convergence {

namespace {

constexpr double PI = 3.14159265358979323846;

float clampf(float p_value, float p_lo, float p_hi) {
	return p_value < p_lo ? p_lo : (p_value > p_hi ? p_hi : p_value);
}

// Weighted quantile of ascending-sorted values, interpolated inside the
// sample that crosses the target mass.
float weighted_quantile(const float *p_q, const float *p_w, int p_n, double p_wsum, double p_fraction) {
	const double target = p_fraction * p_wsum;
	double acc = 0.0;
	for (int i = 0; i < p_n; i++) {
		const double next = acc + p_w[i];
		if (next >= target) {
			if (i == 0 || !(p_w[i] > 0.0f)) {
				return p_q[i];
			}
			const double t = (target - acc) / p_w[i];
			return (float)(p_q[i - 1] + (p_q[i] - p_q[i - 1]) * t);
		}
		acc = next;
	}
	return p_q[p_n - 1];
}

// In-place ascending shell sort of (key, value) pairs: no allocation, no
// recursion, a few hundred elements a few times a second.
void sort_pairs(float *r_key, float *r_val, int p_n) {
	int gap = 1;
	while (gap < p_n / 3) {
		gap = 3 * gap + 1;
	}
	for (; gap >= 1; gap /= 3) {
		for (int i = gap; i < p_n; i++) {
			const float k = r_key[i];
			const float v = r_val[i];
			int j = i;
			while (j >= gap && r_key[j - gap] > k) {
				r_key[j] = r_key[j - gap];
				r_val[j] = r_val[j - gap];
				j -= gap;
			}
			r_key[j] = k;
			r_val[j] = v;
		}
	}
}

float median3(float p_a, float p_b, float p_c) {
	if (p_a > p_b) {
		std::swap(p_a, p_b);
	}
	if (p_b > p_c) {
		p_b = p_c;
	}
	return p_a > p_b ? p_a : p_b;
}

} // namespace

Workspace::Workspace(int p_capacity) {
	const int capacity = p_capacity < 1 ? 1 : p_capacity;
	q.resize(capacity);
	w.resize(capacity);
}

bool estimate_screen_plane(const float *p_q, const float *p_u, const float *p_v, int p_count, float p_histogram_max_q,
		const Params &p_params, Workspace &r_workspace, Estimate &r_estimate) {
	r_estimate = Estimate();
	if (!p_q || !p_u || !p_v) {
		return false;
	}
	int count = std::min(p_count, r_workspace.capacity());
	if (count <= 0 || !(p_histogram_max_q > 0.0f) || std::isinf(p_histogram_max_q)) {
		return false;
	}

	const float sigma = p_params.center_sigma > 0.0f ? p_params.center_sigma : 0.35f;
	const float damp = clampf(p_params.bottom_damp, 0.0f, 1.0f);
	float *ws_q = r_workspace.q.data();
	float *ws_w = r_workspace.w.data();
	double *counts = r_workspace.counts;
	double *sum_q = r_workspace.sum_q;
	double *sm = r_workspace.smooth;

	int n = 0;
	int n_valid = 0;
	double wsum = 0.0;
	double valid_w = 0.0;
	double valid_wq = 0.0;
	for (int i = 0; i < count; i++) {
		float qi = p_q[i];
		if (std::isnan(qi)) {
			continue;
		}
		if (!(qi > 0.0f)) {
			qi = 0.0f; // sky / far plane
		} else if (std::isinf(qi)) {
			qi = FLT_MAX;
		}
		const float dx = (p_u[i] - 0.5f) / sigma;
		const float dy = (p_v[i] - 0.5f) / sigma;
		const float vdamp = 1.0f - (1.0f - damp) * (1.0f - clampf(p_v[i], 0.0f, 1.0f));
		float wi = (float)std::exp(-0.5 * (double)(dx * dx + dy * dy)) * vdamp;
		if (!(wi > 0.0f)) {
			wi = 1e-12f;
		}
		ws_q[n] = qi;
		ws_w[n] = wi;
		n++;
		wsum += wi;
		if (qi > 0.0f) {
			n_valid++;
			valid_w += wi;
			valid_wq += (double)wi * std::min(qi, p_histogram_max_q);
		}
	}
	r_estimate.samples = n;
	r_estimate.valid_samples = n_valid;
	if (n == 0 || !(wsum > 0.0)) {
		return false;
	}

	sort_pairs(ws_q, ws_w, n);
	r_estimate.percentile_q = weighted_quantile(ws_q, ws_w, n, wsum, clampf(p_params.percentile, 0.0f, 100.0f) / 100.0);
	r_estimate.far_q = ws_q[(int)std::floor(0.02 * (n - 1))];
	r_estimate.near_q = ws_q[(int)std::ceil(0.98 * (n - 1))];

	int need = std::max(p_params.min_valid_samples, (int)std::ceil((double)(p_params.min_valid_fraction * (float)n)));
	if (need < 1) {
		need = 1;
	}
	if (n_valid < need) {
		return false;
	}

	const float blend = clampf(p_params.blend, 0.0f, 1.0f);

	// The clump search bins this frame's robust range: the 2nd..98th
	// percentile of the samples with depth (sky is not content), clamped to
	// the histogram's top so that something held against the lens does not
	// stretch it. Sorted ascending: the sky samples (q = 0) come first.
	const int n_sky = n - n_valid;
	const double lo = std::min(ws_q[n_sky + (int)std::floor(0.02 * (n_valid - 1))], p_histogram_max_q);
	const double hi = std::min(ws_q[n_sky + (int)std::ceil(0.98 * (n_valid - 1))], p_histogram_max_q);
	const double span = hi - lo;
	if (!(span > 1e-3 * hi) || !(hi > 0.0)) {
		// One surface: it is its own subject.
		if (!(valid_w > 0.0)) {
			return false;
		}
		r_estimate.clump_q = (float)(valid_wq / valid_w);
		r_estimate.screen_q = blend * r_estimate.percentile_q + (1.0f - blend) * r_estimate.clump_q;
		r_estimate.confidence = (float)(valid_w / wsum);
		r_estimate.valid = r_estimate.confidence >= p_params.min_confidence;
		return r_estimate.valid;
	}

	for (int b = 0; b < BINS; b++) {
		counts[b] = 0.0;
		sum_q[b] = 0.0;
	}
	const double bin_scale = BINS / span;
	const double bin_width = span / BINS;
	for (int i = 0; i < n; i++) {
		const float qi = ws_q[i];
		if (!(qi > 0.0f)) {
			continue; // sky is never the subject; it stays in the percentiles
		}
		const double fb = (qi - lo) * bin_scale;
		const int b = fb >= BINS ? BINS - 1 : (fb <= 0.0 ? 0 : (int)fb);
		counts[b] += ws_w[i];
		sum_q[b] += (double)ws_w[i] * std::min(qi, p_histogram_max_q);
	}

	// Gaussian-smoothed histogram, normalised by the full kernel also at the
	// ends of the range (the far plateau sits in the first bins).
	const double sig = p_params.hist_smooth_bins > 0.0f ? p_params.hist_smooth_bins : 1.5;
	const int rad = (int)std::ceil(3.0 * sig);
	double smax = 0.0;
	double norm = 0.0;
	for (int j = -rad; j <= rad; j++) {
		norm += std::exp(-(double)(j * j) / (2.0 * sig * sig));
	}
	for (int b = 0; b < BINS; b++) {
		double acc = 0.0;
		for (int j = -rad; j <= rad; j++) {
			const int bb = b + j;
			if (bb < 0 || bb >= BINS) {
				continue;
			}
			acc += counts[bb] * std::exp(-(double)(j * j) / (2.0 * sig * sig));
		}
		sm[b] = acc / norm;
		if (sm[b] > smax) {
			smax = sm[b];
		}
	}

	// Peaks outside the far plateau (bins wholly in the far fraction).
	const double far_bins = clampf(p_params.far_exclude, 0.0f, 1.0f) * BINS;
	int best = -1;
	int kept = -1;
	double best_score = -1.0;
	double kept_score = -1.0;
	const bool prefer = p_params.prefer_q >= 0.0f;
	const double prefer_window = p_params.prefer_window * span;
	for (int b = 0; b < BINS; b++) {
		const double l = b > 0 ? sm[b - 1] : -1.0;
		const double r = b < BINS - 1 ? sm[b + 1] : -1.0;
		if (!(sm[b] >= l && sm[b] >= r && sm[b] > p_params.peak_floor * smax && sm[b] > 0.0)) {
			continue;
		}
		if (b + 1 <= far_bins) {
			continue;
		}
		const double c = lo + (b + 0.5) * bin_width;
		const double score = sm[b];
		if (score > best_score) {
			best_score = score;
			best = b;
		}
		if (prefer && std::abs(c - p_params.prefer_q) <= prefer_window && score > kept_score) {
			kept_score = score;
			kept = b;
		}
	}

	if (best < 0) {
		// Only the far plateau has a peak: the percentile alone, with the
		// weakest confidence that counts.
		if (blend <= 0.0f) {
			return false;
		}
		r_estimate.screen_q = r_estimate.percentile_q;
		r_estimate.confidence = p_params.min_confidence > 0.0f ? p_params.min_confidence : 0.06f;
		r_estimate.valid = true;
		return true;
	}
	// Hysteresis: two comparable clumps (a face and the wall behind it) must
	// not trade places from one sample to the next.
	if (kept >= 0 && kept != best && best_score < p_params.switch_ratio * kept_score) {
		best = kept;
	}

	// The clump's own depth: the weighted mean of the samples around the peak.
	// Confidence: the weighted mass within +-4 bins over everything.
	double cw = 0.0;
	double cq = 0.0;
	double near_mass = 0.0;
	for (int j = -4; j <= 4; j++) {
		const int bb = best + j;
		if (bb < 0 || bb >= BINS) {
			continue;
		}
		near_mass += counts[bb];
		if (j >= -1 && j <= 1) {
			cw += counts[bb];
			cq += sum_q[bb];
		}
	}
	r_estimate.clump_q = cw > 0.0 ? (float)(cq / cw) : (float)(lo + (best + 0.5) * bin_width);
	r_estimate.screen_q = blend * r_estimate.percentile_q + (1.0f - blend) * r_estimate.clump_q;
	r_estimate.confidence = (float)(near_mass / wsum);
	r_estimate.valid = r_estimate.confidence >= p_params.min_confidence;
	return r_estimate.valid;
}

float disparity_scale(float p_baseline, float p_tan_half_horizontal_fov) {
	if (!(p_tan_half_horizontal_fov > 1e-6f) || !(p_baseline > 0.0f)) {
		return 0.0f;
	}
	return p_baseline / (2.0f * p_tan_half_horizontal_fov);
}

float disparity(float p_k, float p_ipd_factor, float p_screen_q, float p_q) {
	return p_k * p_ipd_factor * (p_screen_q - p_q);
}

float cap_fraction_from_degrees(float p_degrees, float p_viewing_distance_m, float p_view_width_m) {
	if (!(p_viewing_distance_m > 0.0f) || std::isinf(p_viewing_distance_m)) {
		p_viewing_distance_m = FALLBACK_VIEWING_DISTANCE_M;
	}
	if (!(p_view_width_m > 0.0f) || std::isinf(p_view_width_m)) {
		p_view_width_m = FALLBACK_VIEW_WIDTH_M;
	}
	if (!(p_degrees > 0.0f)) {
		return 0.0f;
	}
	if (p_degrees > 89.0f) {
		p_degrees = 89.0f;
	}
	return (float)(std::tan(p_degrees * PI / 180.0) * p_viewing_distance_m / p_view_width_m);
}

float strength_for_caps(float p_k, float p_authored, float p_screen_q, float p_near_q, float p_far_q, float p_cap_front, float p_cap_behind) {
	float f = p_authored > 0.0f ? p_authored : 0.0f;
	if (!(p_k > 0.0f)) {
		return f;
	}
	if (std::isnan(p_cap_front)) {
		p_cap_front = 0.0f;
	}
	if (std::isnan(p_cap_behind)) {
		p_cap_behind = 0.0f;
	}
	const float front = p_k * (p_near_q - p_screen_q); // in front, at strength 1
	const float behind = p_k * (p_screen_q - p_far_q); // behind, at strength 1
	if (front > 0.0f) {
		f = std::min(f, std::max(p_cap_front, 0.0f) / front);
	}
	if (behind > 0.0f) {
		f = std::min(f, std::max(p_cap_behind, 0.0f) / behind);
	}
	return f;
}

void StrengthGovernor::reset(float p_authored) {
	*this = StrengthGovernor();
	x = last_authored = p_authored > 0.0f ? p_authored : 0.0f;
}

float StrengthGovernor::step(float p_dt, float p_tau, float p_authored, float p_bound) {
	if (!(p_authored > 0.0f)) {
		p_authored = 0.0f;
	}
	const float limit = (std::isnan(p_bound) || p_bound > p_authored) ? p_authored : (p_bound > 0.0f ? p_bound : 0.0f);
	const bool was_free = x >= last_authored - 1e-5f; // riding the authored value
	last_authored = p_authored;
	if (limit <= x) {
		x = limit; // down: at once
		v = 0.0f;
		return x;
	}
	if (was_free && limit >= p_authored) {
		x = p_authored; // no cap in play: the authored value itself moved up
		v = 0.0f;
		return x;
	}
	if (!(p_dt > 0.0f)) {
		return x;
	}
	if (p_dt > 0.5f) {
		p_dt = 0.5f;
	}
	double t = p_tau;
	if (std::isnan(t) || std::isinf(t)) {
		t = 1.0;
	}
	if (t < 1e-3) {
		t = 1e-3;
	}
	const double w = 1.0 / t;
	const double y0 = (double)x - limit;
	const double v0 = v > 0.0f ? v : 0.0f;
	const double kk = v0 + w * y0;
	const double e = std::exp(-w * p_dt);
	float nx = (float)(limit + (y0 + kk * p_dt) * e);
	v = (float)((v0 - w * kk * p_dt) * e);
	if (nx < x) {
		nx = x; // a recovery never goes down
	}
	if (nx >= limit) {
		nx = limit;
		v = 0.0f;
	}
	x = nx;
	return x;
}

void Follower::reset(float p_start) {
	*this = Follower();
	x = target = p_start;
}

void Follower::measure(float p_value, float p_deadband) {
	if (std::isnan(p_value) || std::isinf(p_value)) {
		return;
	}
	if (!have || snap_pending) {
		have = true;
		snap_pending = false;
		target = p_value;
		m0 = m1 = m2 = p_value;
		n_med = 3;
		med_next = 0;
		fast = true;
		fast_time = 0.0f;
		fast_span = std::abs(x - target);
		v = 0.0f;
		return;
	}
	if (med_next == 0) {
		m0 = p_value;
	} else if (med_next == 1) {
		m1 = p_value;
	} else {
		m2 = p_value;
	}
	med_next = (med_next + 1) % 3;
	if (n_med < 3) {
		n_med++;
	}
	const float m = n_med < 3 ? p_value : median3(m0, m1, m2);
	if (std::abs(m - target) > p_deadband) {
		target = m;
	}
}

float Follower::step(float p_dt, float p_tau, float p_tau_fast, float p_fast_max_seconds) {
	if (!have || !(p_dt > 0.0f)) {
		return x;
	}
	if (p_dt > 0.5f) {
		p_dt = 0.5f; // a stalled app resumes gently
	}
	double tau = fast ? p_tau_fast : p_tau;
	if (std::isnan(tau) || std::isinf(tau)) {
		tau = 1.0; // never a one-frame snap
	}
	if (tau < 1e-3) {
		tau = 1e-3;
	}
	const double w = 1.0 / tau;
	// y = x - target; y(t) = (y0 + (v0 + w y0) t) e^(-wt).
	const double y0 = (double)x - target;
	const double v0 = v;
	const double kk = v0 + w * y0;
	const double e = std::exp(-w * p_dt);
	x = (float)(target + (y0 + kk * p_dt) * e);
	v = (float)((v0 - w * kk * p_dt) * e);
	if (fast) {
		fast_time += p_dt;
		if (std::abs(x - target) <= 0.02f * fast_span || fast_time > p_fast_max_seconds) {
			fast = false;
			v = 0.0f;
		}
	}
	return x;
}

} // namespace dxr::auto_convergence
