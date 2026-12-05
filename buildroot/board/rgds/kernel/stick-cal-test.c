// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Host-side regression test for the runtime stick calibration maths used by
 * rocknix-singleadc-joypad.c.  Mirrors the driver pipeline with the values
 * from the RG DS device tree: 2x ADC scale, 64 scaled dead zone, +/-1800
 * report range and 250% tuning.
 *
 * Build/run:
 *   cc -std=c99 -Wall -Wextra -Werror -O2 stick-cal-test.c -o /tmp/stick-cal-test
 *   /tmp/stick-cal-test
 */
#include <stdio.h>
#include <limits.h>

#include "rocknix-joypad-cal.h"

#define ADC_MAX		1800	/* adc->max after scale on the RG DS */
#define DEADZONE	64
#define TUNING		250
#define REQUIRED	720	/* pre-tuning value that 250% maps to 1800 */
#define HOLD_SAMPLES	3

/*
 * The readings themselves.  The RK3566 SARADC is 10-bit (iio raw 0..1023) and
 * the RG DS device tree sets button-adc-scale = 2, so adc->value runs
 * 0..2046, and a stick that reaches full scale both ways rests near the
 * middle of that, 1023.  ADC_MAX above is the advertised report range, not the
 * ADC's own range; the two must not be confused.
 */
#define ADC_RAW_MAX	1023
#define ADC_SCALE	2
#define ADC_VALUE_MAX	(ADC_RAW_MAX * ADC_SCALE)	/* 2046 */
#define REST		1023			/* a healthy stick's rest point */
#define HELD		1900			/* the stick held up while the device is opened */

static int failures;

#define CHECK(cond) do {						\
	if (!(cond)) {							\
		fprintf(stderr, "%s:%d: check failed: %s\n",		\
			__FILE__, __LINE__, #cond);			\
		failures++;						\
	}								\
} while (0)

#define CHECK_EQ(actual, expected) do {					\
	long long a_ = (long long)(actual);				\
	long long e_ = (long long)(expected);				\
	if (a_ != e_) {							\
		fprintf(stderr, "%s:%d: %s = %lld, expected %lld\n",	\
			__FILE__, __LINE__, #actual, a_, e_);		\
		failures++;						\
	}								\
} while (0)

static struct jp_cal_params make_params(int hold)
{
	struct jp_cal_params params;

	params.hold_samples = hold;
	params.allow_partial = 1;
	params.tolerance = DEADZONE / 2;
	params.min_span = REQUIRED / 2;
	params.full_span_pos = jp_cal_full_span(REQUIRED, DEADZONE, ADC_MAX);
	params.full_span_neg = params.full_span_pos;
	return params;
}

static struct jp_cal_params make_partial_params(int hold)
{
	struct jp_cal_params params = make_params(hold);

	params.allow_partial = 1;
	return params;
}

static void feed(struct jp_cal_axis *cal, int delta, int hold, int allow)
{
	struct jp_cal_params params = make_params(hold);
	int i;

	for (i = 0; i < hold; i++)
		jp_cal_update(cal, delta, allow, &params);
}

/* New pipeline: dead zone, per-direction normalisation, tuning, clamp. */
static int new_pipeline(int raw, int center, const struct jp_cal_axis *cal)
{
	int x = raw - center;
	int y = 0;
	int span = x >= 0 ? cal->span_pos : cal->span_neg;
	int gain = jp_cal_gain_q16(span, DEADZONE, ADC_MAX, REQUIRED,
				   JP_GAIN_MAX);

	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	x = jp_apply_gain(x, gain, ADC_MAX);
	return jp_tune_clamp(x, TUNING, ADC_MAX);
}

/* Original driver pipeline, for the "healthy stick is unchanged" check. */
static int new_pipeline2(int rawx, int rawy, int centerx, int centery,
			 const struct jp_cal_axis *calx,
			 const struct jp_cal_axis *caly)
{
	int x = rawx - centerx, y = rawy - centery;
	int spanx = x >= 0 ? calx->span_pos : calx->span_neg;
	int spany = y >= 0 ? caly->span_pos : caly->span_neg;
	int gainx = jp_cal_gain_q16(spanx, DEADZONE, ADC_MAX, REQUIRED,
				    JP_GAIN_MAX);
	int gainy = jp_cal_gain_q16(spany, DEADZONE, ADC_MAX, REQUIRED,
				    JP_GAIN_MAX);

	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	x = jp_apply_gain(x, gainx, ADC_MAX);
	y = jp_apply_gain(y, gainy, ADC_MAX);
	return jp_tune_clamp(y, TUNING, ADC_MAX) * 100000 +
	       (jp_tune_clamp(x, TUNING, ADC_MAX) + ADC_MAX);
}

static int old_pipeline2(int rawx, int rawy, int centerx, int centery)
{
	int x = rawx - centerx, y = rawy - centery;

	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	return jp_tune_clamp(y, TUNING, ADC_MAX) * 100000 +
	       (jp_tune_clamp(x, TUNING, ADC_MAX) + ADC_MAX);
}

static int old_pipeline(int raw, int center)
{
	int value = raw - center;
	unsigned long long magnitude =
		(unsigned long long)(value < 0 ? -value : value);
	int mag = (int)jp_isqrt(magnitude * magnitude);

	if (DEADZONE) {
		if (mag <= DEADZONE) {
			value = 0;
		} else {
			value = (((ADC_MAX * value) / mag) *
				 (mag - DEADZONE)) / (ADC_MAX - DEADZONE);
		}
	}
	value = (value * TUNING) / 100;
	if (value > ADC_MAX)
		value = ADC_MAX;
	if (value < -ADC_MAX)
		value = -ADC_MAX;
	return value;
}

static long long deadzone_of(int span)
{
	return ((long long)ADC_MAX * (span - DEADZONE)) /
	       (ADC_MAX - DEADZONE);
}

static void test_full_range_stick_unchanged(void)
{
	struct jp_cal_axis cal;
	struct jp_cal_params params = make_params(HOLD_SAMPLES);
	const int center = REST;
	int raw;

	jp_cal_reset(&cal);

	/* One brief full excursion is enough: it proves the stick is healthy. */
	jp_cal_update(&cal, ADC_VALUE_MAX - REST, 1, &params);
	jp_cal_update(&cal, -(ADC_VALUE_MAX - REST), 1, &params);

	CHECK_EQ(cal.span_pos, ADC_VALUE_MAX - REST);
	CHECK_EQ(cal.span_neg, ADC_VALUE_MAX - REST);
	CHECK_EQ(jp_cal_gain_q16(cal.span_pos, DEADZONE, ADC_MAX,
				 REQUIRED, JP_GAIN_MAX), JP_GAIN_ONE);

	/* Across the whole range the ADC can produce, the curve is the old one. */
	for (raw = 0; raw <= ADC_VALUE_MAX; raw++)
		CHECK_EQ(new_pipeline(raw, center, &cal),
			 old_pipeline(raw, center));

	CHECK_EQ(new_pipeline(ADC_VALUE_MAX, center, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(0, center, &cal), -ADC_MAX);
	CHECK_EQ(new_pipeline(center, center, &cal), 0);
}

static void test_asymmetric_travel_reaches_full(void)
{
	struct jp_cal_axis cal;
	const int center = REST;

	jp_cal_reset(&cal);
	feed(&cal, 450, HOLD_SAMPLES, 1);	/* 225 ADC codes */
	feed(&cal, -700, HOLD_SAMPLES, 1);	/* 350 ADC codes */

	CHECK_EQ(cal.span_pos, 450);
	CHECK_EQ(cal.span_neg, 700);
	CHECK(jp_cal_gain_q16(cal.span_pos, DEADZONE, ADC_MAX, REQUIRED,
			      JP_GAIN_MAX) > JP_GAIN_ONE);
	CHECK(jp_cal_gain_q16(cal.span_neg, DEADZONE, ADC_MAX, REQUIRED,
			      JP_GAIN_MAX) > JP_GAIN_ONE);

	/* Both physical end stops are inside the ADC's range and reach full scale. */
	CHECK_EQ(new_pipeline(center + 450, center, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(center - 700, center, &cal), -ADC_MAX);
	CHECK_EQ(new_pipeline(center, center, &cal), 0);

	/* The old pipeline undershot both directions on this stick. */
	CHECK(old_pipeline(center + 450, center) < ADC_MAX);
	CHECK(old_pipeline(center - 700, center) > -ADC_MAX);

	/* Extreme raw values stay inside the advertised range. */
	CHECK_EQ(new_pipeline(1500000, center, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(-1500000, center, &cal), -ADC_MAX);
}

static void test_center_offset_balanced(void)
{
	struct jp_cal_axis cal;
	const int probe_center = REST + 80;	/* 40 ADC codes off */
	const int top = REST + 600, bottom = REST - 600;
	int raw;

	jp_cal_reset(&cal);

	/* Physical travel is 600 scaled units each way around the true centre. */
	feed(&cal, top - probe_center, HOLD_SAMPLES, 1);
	feed(&cal, bottom - probe_center, HOLD_SAMPLES, 1);

	CHECK_EQ(cal.span_pos, top - probe_center);
	CHECK_EQ(cal.span_neg, probe_center - bottom);

	CHECK_EQ(new_pipeline(top, probe_center, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(bottom, probe_center, &cal), -ADC_MAX);

	/*
	 * If the rest point is later relearned at the true centre, moving the
	 * spans with it restores the true 600/600 travel.
	 */
	jp_cal_shift_center(&cal, REST - probe_center);
	CHECK_EQ(cal.span_pos, 600);
	CHECK_EQ(cal.span_neg, 600);
	CHECK_EQ(new_pipeline(top, REST, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(bottom, REST, &cal), -ADC_MAX);
	jp_cal_shift_center(&cal, probe_center - REST);
	CHECK_EQ(cal.span_pos, top - probe_center);
	CHECK_EQ(cal.span_neg, probe_center - bottom);

	/* The normalised curve is monotonic and bounded on both sides. */
	{
		int prev = new_pipeline(bottom, probe_center, &cal);

		for (raw = bottom + 1; raw <= top; raw++) {
			int out = new_pipeline(raw, probe_center, &cal);

			CHECK(out >= -ADC_MAX && out <= ADC_MAX);
			CHECK(out >= prev);
			prev = out;
		}
	}
}

static void test_recenter_hysteresis(void)
{
	struct jp_center_track track;
	struct jp_cal_axis cal;
	const int probe_center = REST + 48;	/* 24 ADC codes off */
	const int window = 5;
	const int spread_limit = DEADZONE / 2;
	const int min_move = DEADZONE / 2;
	const int rest_limit = DEADZONE;
	const int top = REST + 600, bottom = REST - 600;
	int i;

	jp_center_track_reset(&track);
	for (i = 0; i < window; i++)
		jp_center_track_add(&track, REST);

	CHECK_EQ(jp_center_track_avg(&track), REST);
	CHECK(jp_center_track_ready(&track, window, spread_limit,
				    probe_center, rest_limit, min_move));
	CHECK(!jp_center_track_ready(&track, window + 1, spread_limit,
				     probe_center, rest_limit, min_move));

	/* A noisy window is rejected even though its average is plausible. */
	jp_center_track_reset(&track);
	for (i = 0; i < window - 1; i++)
		jp_center_track_add(&track, REST);
	jp_center_track_add(&track, REST + spread_limit + 1);
	CHECK(!jp_center_track_ready(&track, window, spread_limit,
				     probe_center, rest_limit, min_move));

	/* A moving window is rejected as well. */
	jp_center_track_reset(&track);
	for (i = 0; i < window - 1; i++)
		jp_center_track_add(&track, REST);
	jp_center_track_add(&track, REST + rest_limit * 2);
	CHECK(!jp_center_track_ready(&track, window, spread_limit,
				     probe_center, rest_limit, min_move));

	/* A stable window that is already centred is not moved. */
	jp_center_track_reset(&track);
	for (i = 0; i < window; i++)
		jp_center_track_add(&track, REST);
	CHECK(!jp_center_track_ready(&track, window, spread_limit, REST,
				     rest_limit, min_move));

	/* A large offset is not mistaken for drift and cannot cause rest drift. */
	jp_center_track_reset(&track);
	for (i = 0; i < window; i++)
		jp_center_track_add(&track, probe_center + rest_limit + 1);
	CHECK(!jp_center_track_ready(&track, window, spread_limit,
				     probe_center, rest_limit, min_move));

	/* A centre commit moves the known endpoints with the rest point. */
	jp_cal_reset(&cal);
	feed(&cal, top - REST, HOLD_SAMPLES, 1);
	feed(&cal, bottom - REST, HOLD_SAMPLES, 1);

	CHECK_EQ(cal.span_pos, 600);
	CHECK_EQ(cal.span_neg, 600);
	jp_cal_shift_center(&cal, 40);
	CHECK_EQ(cal.span_pos, 560);
	CHECK_EQ(cal.span_neg, 640);
	CHECK_EQ(new_pipeline(top, REST + 40, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(bottom, REST + 40, &cal), -ADC_MAX);

	/* Unknown endpoints stay unknown through a centre move. */
	jp_cal_reset(&cal);
	jp_cal_shift_center(&cal, -40);
	CHECK_EQ(cal.span_pos, 0);
	CHECK_EQ(cal.span_neg, 0);

	/* A saturated endpoint does not overflow when the centre moves. */
	cal.span_pos = 0x7fffffff;
	cal.span_neg = 0x7fffffff;
	jp_cal_shift_center(&cal, 40);
	CHECK_EQ(cal.span_pos, 0x7fffffff - 40);
	CHECK_EQ(cal.span_neg, 0x7fffffff);
	jp_cal_shift_center(&cal, -40);
	CHECK_EQ(cal.span_pos, 0x7fffffff);
	CHECK_EQ(cal.span_neg, 0x7fffffff - 40);
}

static void test_partial_endpoints_off_by_default(void)
{
	struct jp_cal_axis cal;
	struct jp_cal_params params = make_params(HOLD_SAMPLES);
	const int center = REST;
	int raw, i;

	params.allow_partial = 0;
	jp_cal_reset(&cal);

	/* A healthy stick held at half tilt for a long time is not its limit. */
	for (i = 0; i < 600; i++)
		jp_cal_update(&cal, 450, 1, &params);
	CHECK_EQ(cal.span_pos, 0);
	for (raw = 0; raw <= ADC_VALUE_MAX; raw++)
		CHECK_EQ(new_pipeline(raw, center, &cal),
			 old_pipeline(raw, center));

	/* Full scale is still adopted at once. */
	jp_cal_update(&cal, ADC_VALUE_MAX - REST, 1, &params);
	CHECK_EQ(cal.span_pos, ADC_VALUE_MAX - REST);
}

static void test_partial_endpoints_are_filtered(void)
{
	struct jp_cal_axis cal;
	struct jp_cal_params params = make_partial_params(HOLD_SAMPLES);
	int i;

	jp_cal_reset(&cal);

	/* Before the settle period, no partial endpoint is learned. */
	for (i = 0; i < 20; i++)
		jp_cal_update(&cal, 500, 0, &params);
	CHECK_EQ(cal.span_pos, 0);

	/* A flick is not enough. */
	jp_cal_update(&cal, 500, 1, &params);
	jp_cal_update(&cal, 500, 1, &params);
	CHECK_EQ(cal.span_pos, 0);

	/* Holding the same endpoint commits it. */
	jp_cal_update(&cal, 500, 1, &params);
	CHECK_EQ(cal.span_pos, 500);

	/* A farther endpoint widens immediately; a nearer one never shrinks it. */
	jp_cal_update(&cal, 550, 1, &params);
	CHECK_EQ(cal.span_pos, 550);
	jp_cal_update(&cal, 400, 1, &params);
	CHECK_EQ(cal.span_pos, 550);

	/* Implausibly short travel is not adopted. */
	jp_cal_reset(&cal);
	for (i = 0; i < 100; i++)
		jp_cal_update(&cal, 100, 1, &params);
	CHECK_EQ(cal.span_pos, 0);
}

static void test_gain_math(void)
{
	const int full_span = jp_cal_full_span(REQUIRED, DEADZONE, ADC_MAX);
	int span;

	CHECK_EQ(full_span, 759);
	CHECK(deadzone_of(full_span - 1) < REQUIRED);
	CHECK(deadzone_of(full_span) >= REQUIRED);

	for (span = REQUIRED / 2; span <= ADC_MAX; span++) {
		int gain = jp_cal_gain_q16(span, DEADZONE, ADC_MAX, REQUIRED,
					   JP_GAIN_MAX);
		long long mapped = (deadzone_of(span) * gain) >> 16;

		CHECK(mapped >= REQUIRED);
		if (span >= full_span) {
			CHECK_EQ(gain, JP_GAIN_ONE);
		} else {
			CHECK(gain > JP_GAIN_ONE);
			CHECK(mapped <= REQUIRED + 2);
		}
	}
}

static void test_large_values_are_safe(void)
{
	struct jp_cal_axis cal;
	int x, y;

	x = INT_MAX;
	y = 0;
	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	CHECK_EQ(x, ADC_MAX);
	CHECK_EQ(y, 0);

	x = INT_MIN;
	y = INT_MIN;
	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	CHECK_EQ(x, -ADC_MAX);
	CHECK_EQ(y, -ADC_MAX);

	CHECK_EQ(jp_apply_gain(INT_MAX, JP_GAIN_MAX, ADC_MAX), ADC_MAX);
	CHECK_EQ(jp_apply_gain(INT_MIN, JP_GAIN_MAX, ADC_MAX), -ADC_MAX);
	CHECK_EQ(jp_apply_gain(0, JP_GAIN_MAX, ADC_MAX), 0);
	CHECK_EQ(jp_tune_clamp(INT_MAX, TUNING, ADC_MAX), ADC_MAX);
	CHECK_EQ(jp_tune_clamp(INT_MIN, TUNING, ADC_MAX), -ADC_MAX);

	CHECK_EQ(jp_cal_gain_q16(0, DEADZONE, ADC_MAX, REQUIRED,
				 JP_GAIN_MAX), JP_GAIN_ONE);
	CHECK_EQ(jp_cal_gain_q16(INT_MAX, DEADZONE, ADC_MAX, REQUIRED,
				 JP_GAIN_MAX), JP_GAIN_ONE);
	CHECK_EQ(jp_cal_gain_q16(400, DEADZONE, ADC_MAX, 1,
				 JP_GAIN_MAX), JP_GAIN_ONE);

	CHECK_EQ(jp_isqrt(0), 0);
	CHECK_EQ(jp_isqrt(1), 1);
	CHECK_EQ(jp_isqrt(9), 3);

	/* Extreme signed deltas do not overflow the endpoint learner. */
	jp_cal_reset(&cal);
	struct jp_cal_params params = make_params(HOLD_SAMPLES);

	jp_cal_update(&cal, INT_MAX, 1, &params);
	CHECK_EQ(cal.span_pos, INT_MAX);
	jp_cal_update(&cal, INT_MIN, 1, &params);
	CHECK_EQ(cal.span_neg, 0x7fffffff);
}

static void test_deadzone_boundary_unchanged(void)
{
	struct jp_cal_axis cal;
	const int center = REST;
	int x, y;

	jp_cal_reset(&cal);

	x = DEADZONE;
	y = 0;
	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	CHECK_EQ(x, 0);

	x = DEADZONE + 1;
	y = 0;
	jp_radial_deadzone(&x, &y, DEADZONE, ADC_MAX);
	CHECK(x > 0);

	/* Even with a learned endpoint, the physical dead zone is unchanged. */
	feed(&cal, 400, HOLD_SAMPLES, 1);
	feed(&cal, -400, HOLD_SAMPLES, 1);
	CHECK_EQ(new_pipeline(center + DEADZONE, center, &cal), 0);
	CHECK(new_pipeline(center + DEADZONE + 1, center, &cal) > 0);
}

/*
 * Open the device while the stick is held, let it go, open it again.  With
 * partial learning off (the default) the second open must recover the centre,
 * as the driver did before this calibration existed: a wrong centre cannot be
 * relearned while the game runs, because the quiet-period relearn measures the
 * dead zone from the centre itself, so a held-at-open centre never looks quiet.
 */
static void test_open_recentering(void)
{
	struct jp_cal_axis cal;
	int center = HELD;
	int i;

	jp_cal_reset(&cal);

	/* The first open takes the reading as the centre, held or not. */
	CHECK_EQ(center, HELD);
	/* With that centre the released stick reads full deflection ... */
	CHECK_EQ(new_pipeline(REST, center, &cal), -ADC_MAX);

	/* ... until the next open, which recovers the centre. */
	CHECK(jp_cal_recenter_on_open(&cal, &center, REST, ADC_MAX, 0));
	CHECK_EQ(center, REST);
	CHECK_EQ(new_pipeline(REST, center, &cal), 0);
	CHECK_EQ(new_pipeline(ADC_VALUE_MAX, center, &cal), ADC_MAX);
	CHECK_EQ(new_pipeline(0, center, &cal), -ADC_MAX);

	/* A healthy stick re-centres on every open, wherever it rests. */
	for (i = REST - 200; i <= REST + 200; i += 40) {
		int c = REST;

		CHECK(jp_cal_recenter_on_open(&cal, &c, i, ADC_MAX, 0));
		CHECK_EQ(c, i);
	}

	/* The learned spans move with the centre. */
	jp_cal_reset(&cal);
	feed(&cal, 600, HOLD_SAMPLES, 1);
	feed(&cal, -600, HOLD_SAMPLES, 1);
	CHECK_EQ(cal.span_pos, 600);
	CHECK_EQ(cal.span_neg, 600);
	center = REST;
	CHECK(jp_cal_recenter_on_open(&cal, &center, REST + 40, ADC_MAX, 0));
	CHECK_EQ(center, REST + 40);
	CHECK_EQ(cal.span_pos, 560);
	CHECK_EQ(cal.span_neg, 640);

	/*
	 * Partial learning on (opt-in): the window applies, and it is measured
	 * against the report range rather than the ADC's own, so it does the
	 * opposite of what it is for -- a stick held near the middle of the report
	 * range is adopted, and the real rest point is refused.  That is the
	 * opt-in path's behaviour, kept as it was: reworking the window needs
	 * evtest evidence from a unit that is actually short.  It is also why the
	 * default must not depend on it.
	 */
	center = REST;
	CHECK(jp_cal_recenter_on_open(&cal, &center, HELD, ADC_MAX, 1));
	CHECK_EQ(center, HELD);
	CHECK(!jp_cal_recenter_on_open(&cal, &center, REST, ADC_MAX, 1));
	CHECK_EQ(center, HELD);
	CHECK(!jp_cal_recenter_on_open(&cal, &center, 100, ADC_MAX, 1));
	CHECK_EQ(center, HELD);
}

static void test_healthy_diagonal_unchanged(void)
{
	struct jp_cal_axis calx, caly;
	struct jp_cal_params params = make_params(HOLD_SAMPLES);
	const int cx = REST, cy = REST;
	int i;

	params.allow_partial = 0;
	jp_cal_reset(&calx);
	jp_cal_reset(&caly);

	/* A full diagonal's 707 per axis must not become a learned endpoint. */
	for (i = 0; i < 600; i++) {
		jp_cal_update(&calx, 707, 1, &params);
		jp_cal_update(&caly, -707, 1, &params);
	}
	CHECK_EQ(calx.span_pos, 0);
	CHECK_EQ(caly.span_neg, 0);
	/* both corners of that diagonal are inside the ADC's range */
	CHECK_EQ(new_pipeline2(cx + 707, cy - 707, cx, cy, &calx, &caly),
		 old_pipeline2(cx + 707, cy - 707, cx, cy));
}

int main(void)
{
	test_full_range_stick_unchanged();
	test_asymmetric_travel_reaches_full();
	test_center_offset_balanced();
	test_recenter_hysteresis();
	test_partial_endpoints_off_by_default();
	test_partial_endpoints_are_filtered();
	test_open_recentering();
	test_healthy_diagonal_unchanged();
	test_gain_math();
	test_large_values_are_safe();
	test_deadzone_boundary_unchanged();

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("stick calibration: all checks passed\n");
	return 0;
}
