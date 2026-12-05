/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Runtime stick calibration maths for the ROCKNIX single-ADC joypad driver.
 *
 * The driver sees only a fraction of the ADC range on some units: the two
 * directions of one axis can travel by different amounts and the rest point
 * sampled at probe time can be offset.  These helpers widen the observed
 * endpoints, re-centre at rest and scale each direction so that the physical
 * end stop maps to the advertised +-ADC range.
 *
 * The file deliberately has no kernel dependencies: the same code is built by
 * the host-side regression test (stick-cal-test.c).
 */
#ifndef ROCKNIX_JOYPAD_CAL_H
#define ROCKNIX_JOYPAD_CAL_H

/* 16.16 fixed point gain; 1.0 leaves the existing pipeline untouched. */
#define JP_GAIN_ONE	(1 << 16)
#define JP_GAIN_MAX	(4 << 16)

struct jp_cal_params {
	int hold_samples;	/* samples an endpoint must persist */
	int allow_partial;	/* learn an endpoint short of full scale */
	int min_span;		/* smallest credible travel, scaled units */
	int tolerance;		/* endpoint plateau tolerance, scaled units */
	int full_span_pos;	/* travel that already reaches full scale */
	int full_span_neg;
};

struct jp_cal_axis {
	int span_pos;		/* committed travel, scaled units, 0 = unknown */
	int span_neg;
	int cand_pos;		/* endpoint being timed */
	int cand_neg;
	unsigned int hold_pos;
	unsigned int hold_neg;
};

struct jp_center_track {
	long long sum;
	unsigned int count;
	int min;
	int max;
};

static inline unsigned long long jp_isqrt(unsigned long long value)
{
	unsigned long long root = 0;
	unsigned long long bit = 1ULL << 62;

	while (bit > value)
		bit >>= 2;
	while (bit) {
		if (value >= root + bit) {
			value -= root + bit;
			root = (root >> 1) + bit;
		} else {
			root >>= 1;
		}
		bit >>= 2;
	}
	return root;
}

static inline unsigned long long jp_abs_ll(long long value)
{
	if (value < 0)
		return (unsigned long long)(-(value + 1)) + 1;
	return (unsigned long long)value;
}

/*
 * Scaled radial dead zone.  Kept in the scaled-ADC domain (before the
 * calibration gain) so its physical size does not change when an axis is
 * normalised.  Arithmetic matches the original driver for in-range values;
 * 64-bit intermediates and a final clamp also make extreme inputs safe.
 */
static inline void jp_radial_deadzone(int *x, int *y, int deadzone,
				      int input_max)
{
	long long xv = *x;
	long long yv = *y;
	unsigned long long mag;

	if (deadzone <= 0)
		return;

	mag = jp_isqrt(jp_abs_ll(xv) * jp_abs_ll(xv) +
		       jp_abs_ll(yv) * jp_abs_ll(yv));
	if (mag <= (unsigned long long)deadzone) {
		*x = 0;
		*y = 0;
		return;
	}
	if (input_max <= deadzone)
		return;

	xv = ((long long)input_max * xv) / (long long)mag;
	xv = xv * (long long)(mag - (unsigned long long)deadzone) /
	     (input_max - deadzone);
	yv = ((long long)input_max * yv) / (long long)mag;
	yv = yv * (long long)(mag - (unsigned long long)deadzone) /
	     (input_max - deadzone);

	if (xv > input_max)
		xv = input_max;
	if (xv < -input_max)
		xv = -input_max;
	if (yv > input_max)
		yv = input_max;
	if (yv < -input_max)
		yv = -input_max;

	*x = (int)xv;
	*y = (int)yv;
}

/*
 * Travel at which the original tuning gain already reaches input_max, i.e.
 * deadzone(span) >= required.  Validated by the host test.
 */
static inline int jp_cal_full_span(int required, int deadzone, int input_max)
{
	long long span;

	if (input_max <= deadzone || required <= 0)
		return required < 0 ? 0 : required;

	span = deadzone +
	       (((long long)required * (input_max - deadzone) + input_max - 1) /
		input_max);
	if (span > input_max)
		span = input_max;
	if (span < 0)
		span = 0;
	return (int)span;
}

/*
 * Gain that maps the learned endpoint of one direction onto the pre-tuning
 * value that the existing gain needs for full scale.  Returns 1.0 for an
 * unknown endpoint and for any stick that already reaches full scale, so a
 * healthy stick keeps the old curve exactly.
 */
static inline int jp_cal_gain_q16(int span, int deadzone, int input_max,
				  int required, int max_gain)
{
	long long dzone_span;
	long long gain;

	if (span <= deadzone || deadzone < 0 || input_max <= deadzone ||
	    required <= 0)
		return JP_GAIN_ONE;

	dzone_span = ((long long)input_max * (span - deadzone)) /
		     (input_max - deadzone);
	if (dzone_span <= 0)
		return JP_GAIN_ONE;
	if (dzone_span >= required)
		return JP_GAIN_ONE;

	gain = (((long long)required * JP_GAIN_ONE) + dzone_span - 1) /
	       dzone_span;
	if (gain < JP_GAIN_ONE)
		gain = JP_GAIN_ONE;
	if (gain > max_gain)
		gain = max_gain;
	return (int)gain;
}

static inline int jp_apply_gain(int value, int gain_q16, int limit)
{
	unsigned long long mag;

	if (gain_q16 <= JP_GAIN_ONE)
		return value;

	mag = jp_abs_ll(value);
	mag = (mag * (unsigned int)gain_q16 + 0xffffULL) >> 16;
	if (limit > 0 && mag > (unsigned long long)limit)
		mag = limit;
	return value < 0 ? -(int)mag : (int)mag;
}

static inline int jp_tune_clamp(int value, int tuning, int limit)
{
	long long scaled = value;

	if (tuning > 0)
		scaled = (scaled * tuning) / 100;
	if (scaled > limit)
		scaled = limit;
	if (scaled < -limit)
		scaled = -limit;
	return (int)scaled;
}

static inline void jp_cal_reset(struct jp_cal_axis *cal)
{
	cal->span_pos = 0;
	cal->span_neg = 0;
	cal->cand_pos = 0;
	cal->cand_neg = 0;
	cal->hold_pos = 0;
	cal->hold_neg = 0;
}

static inline void jp_cal_reset_candidates(struct jp_cal_axis *cal)
{
	cal->cand_pos = 0;
	cal->cand_neg = 0;
	cal->hold_pos = 0;
	cal->hold_neg = 0;
}

/*
 * Move the learned endpoints with the rest point.  Spans are measured from
 * the old centre, so a centre that moves by @shift makes the positive span
 * that much shorter and the negative span that much longer.  Keeping the
 * spans avoids throwing calibration away every time the rest point settles
 * at a slightly different value.
 */
static inline void jp_cal_shift_center(struct jp_cal_axis *cal, int shift)
{
	int max = 0x7fffffff;

	if (shift > 0) {
		if (cal->span_pos > 0) {
			cal->span_pos -= shift;
			if (cal->span_pos < 1)
				cal->span_pos = 1;
		}
		if (cal->span_neg > 0) {
			if (cal->span_neg > max - shift)
				cal->span_neg = max;
			else
				cal->span_neg += shift;
		}
	} else if (shift < 0) {
		shift = -shift;
		if (cal->span_pos > 0) {
			if (cal->span_pos > max - shift)
				cal->span_pos = max;
			else
				cal->span_pos += shift;
		}
		if (cal->span_neg > 0) {
			cal->span_neg -= shift;
			if (cal->span_neg < 1)
				cal->span_neg = 1;
		}
	}
	jp_cal_reset_candidates(cal);
}

/*
 * Track one direction.  A value that already reaches full scale is adopted
 * immediately: it proves the stick is healthy and must never receive gain,
 * even if the user only touched the end stop briefly.  A shorter endpoint is
 * adopted only when partial learning is enabled and after it has been held
 * for hold_samples, which filters flicks through the middle of the travel.
 * Once committed, a farther sample widens the endpoint directly (that can
 * only lower the gain).
 */
static inline void jp_cal_side_update(int delta, int *span, int *cand,
				      unsigned int *hold, int full_span,
				      int allow_partial,
				      const struct jp_cal_params *params)
{
	if (delta <= 0)
		return;

	if (full_span > 0 && delta >= full_span) {
		if (delta > *span)
			*span = delta;
		*cand = delta;
		*hold = 0;
		return;
	}

	if (*span > 0) {
		if (delta > *span)
			*span = delta;
		return;
	}

	if (!allow_partial || !params->allow_partial) {
		*cand = delta;
		*hold = 0;
		return;
	}

	if ((long long)delta > (long long)*cand + params->tolerance) {
		*cand = delta;
		*hold = 1;
	} else if ((long long)delta + params->tolerance >= *cand) {
		if (*hold != ~0U)
			(*hold)++;
	} else {
		*cand = delta;
		*hold = 1;
	}

	if (*hold >= (unsigned int)params->hold_samples &&
	    *cand >= params->min_span && *cand > *span)
		*span = *cand;
}

static inline void jp_cal_update(struct jp_cal_axis *cal, int delta,
				 int allow_partial,
				 const struct jp_cal_params *params)
{
	long long d = delta;

	/*
	 * Each ADC channel reports one axis, so the sign of the delta is the
	 * direction of travel and the two ends are learned independently.
	 * Clamp the magnitude before narrowing so INT_MIN is safe.
	 */
	if (d > 0x7fffffffLL)
		d = 0x7fffffffLL;
	if (d > 0)
		jp_cal_side_update((int)d, &cal->span_pos, &cal->cand_pos,
				   &cal->hold_pos, params->full_span_pos,
				   allow_partial, params);
	else if (d < 0) {
		d = -d;
		if (d > 0x7fffffffLL)
			d = 0x7fffffffLL;
		jp_cal_side_update((int)d, &cal->span_neg, &cal->cand_neg,
				   &cal->hold_neg, params->full_span_neg,
				   allow_partial, params);
	}
}

/*
 * Re-centre when a program opens the device.
 *
 * With partial endpoint learning off -- the default, and the only mode a
 * healthy unit runs in -- the reading becomes the centre on every open, as
 * the driver did before this calibration existed.  A stick that was held
 * while the device was opened is then corrected by the next open, once it has
 * been let go, and the learned spans move with the centre.  That recovery is
 * the whole point of re-centring at open, so it must not depend on where the
 * reading falls.
 *
 * With partial learning on, a stick held at an end stop must not become the
 * centre from which short endpoints are then measured, so the reading is
 * adopted only inside a window.  That window is measured against @max, the
 * advertised report range, and not against the ADC's own range (0..2046 at
 * scale 2, where a healthy stick rests near 1023): it accepts
 * [max - max/3, max + max/3] = [1200, 2400].  A real rest point falls outside
 * it, and a stick held near the middle of the report range falls inside it --
 * the opposite of what the window is for.  It is kept as it was, because
 * reworking it needs evtest evidence from a unit that is actually short; that
 * is also why the default must not depend on it.
 */
static inline int jp_cal_recenter_on_open(struct jp_cal_axis *cal,
					  int *center, int value, int max,
					  int allow_partial)
{
	long long diff = (long long)value - max;

	if (!allow_partial) {
		jp_cal_shift_center(cal, value - *center);
		*center = value;
		return 1;
	}

	if (max <= 0)
		return 0;
	if (diff < 0)
		diff = -diff;
	if (diff > max / 3)
		return 0;
	jp_cal_shift_center(cal, value - *center);
	*center = value;
	return 1;
}

static inline void jp_center_track_reset(struct jp_center_track *track)
{
	track->sum = 0;
	track->count = 0;
	track->min = 0;
	track->max = 0;
}

static inline void jp_center_track_add(struct jp_center_track *track, int value)
{
	if (!track->count) {
		track->min = value;
		track->max = value;
	} else {
		if (value < track->min)
			track->min = value;
		if (value > track->max)
			track->max = value;
	}
	track->sum += value;
	track->count++;
}

static inline int jp_center_track_avg(const struct jp_center_track *track)
{
	if (!track->count)
		return 0;
	return (int)(track->sum / (long long)track->count);
}

static inline int jp_center_track_spread(const struct jp_center_track *track)
{
	if (!track->count)
		return 0;
	return track->max - track->min;
}

static inline int jp_center_track_ready(const struct jp_center_track *track,
					unsigned int window, int spread_limit,
					int old_center, int rest_limit,
					int min_move)
{
	int diff;

	if (track->count < window)
		return 0;
	if (jp_center_track_spread(track) > spread_limit)
		return 0;

	diff = jp_center_track_avg(track) - old_center;
	if (diff < 0)
		diff = -diff;
	return diff >= min_move && diff <= rest_limit;
}

#endif /* ROCKNIX_JOYPAD_CAL_H */
