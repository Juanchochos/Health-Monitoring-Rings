#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <unity.h>

#include "../common/synth.h"
#include "app_config.h"
#include "dsp_pipeline.h"
#include "dsp_util.h"
#include "pat.h"
#include "vitals.h"

void setUp(void) {}
void tearDown(void) {}

// ------------------------------------------------------------ helpers ----

static void test_median_and_mad(void)
{
  const float odd[] = {5, 1, 4, 2, 3};
  const float even[] = {4, 1, 3, 2};
  TEST_ASSERT_EQUAL_FLOAT(3.0f, dsp_median(odd, 5));
  TEST_ASSERT_EQUAL_FLOAT(2.5f, dsp_median(even, 4));
  TEST_ASSERT_EQUAL_FLOAT(1.0f, dsp_mad(odd, 5, 3.0f));
}

static void test_rate_tracker(void)
{
  rate_tracker_t rt;
  rate_tracker_init(&rt, 300000u, 2000000u);
  float bpm;
  TEST_ASSERT_FALSE(rate_tracker_add(&rt, 1000000u));
  TEST_ASSERT_TRUE(rate_tracker_add(&rt, 1800000u));
  TEST_ASSERT_FALSE(rate_tracker_bpm(&rt, &bpm));
  TEST_ASSERT_TRUE(rate_tracker_add(&rt, 2600000u));
  TEST_ASSERT_TRUE(rate_tracker_bpm(&rt, &bpm));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 75.0f, bpm);

  // Out-of-range intervals (double detection, missed beat) are ignored.
  TEST_ASSERT_FALSE(rate_tracker_add(&rt, 2700000u));
  TEST_ASSERT_TRUE(rate_tracker_add(&rt, 3400000u));
  TEST_ASSERT_FALSE(rate_tracker_add(&rt, 6000000u));
  TEST_ASSERT_TRUE(rate_tracker_bpm(&rt, &bpm));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 75.0f, bpm);
}

static ppg_beat_t ppg_at(uint32_t foot_us, uint32_t peak_us)
{
  ppg_beat_t b = {foot_us, peak_us, 1000.0f, 100000.0f};
  return b;
}

static void test_pat_matches_latest_r_in_window(void)
{
  pat_t p;
  pat_init(&p, PAT_MIN_US, PAT_MAX_US);
  pat_add_r_peak(&p, 1000000u);
  pat_add_r_peak(&p, 1800000u);
  pat_result_t res;

  // Foot 200 ms after the second R (and 1 s after the first: out of window).
  ppg_beat_t b = ppg_at(2000000u, 2090000u);
  TEST_ASSERT_TRUE(pat_add_ppg_beat(&p, &b, &res));
  TEST_ASSERT_EQUAL_UINT32(1800000u, res.r_peak_t_us);
  TEST_ASSERT_EQUAL_UINT32(200000u, res.pat_foot_us);
  TEST_ASSERT_EQUAL_UINT32(290000u, res.pat_peak_us);
  TEST_ASSERT_TRUE(res.foot_valid && res.peak_valid);

  // The same R cannot be matched twice.
  b = ppg_at(2010000u, 2100000u);
  TEST_ASSERT_FALSE(pat_add_ppg_beat(&p, &b, &res));

  // Too soon after an R (< PAT_MIN_US) does not match.
  pat_add_r_peak(&p, 2600000u);
  b = ppg_at(2650000u, 2700000u);
  TEST_ASSERT_FALSE(pat_add_ppg_beat(&p, &b, &res));
}

static void test_pat_flags_outliers(void)
{
  pat_t p;
  pat_init(&p, PAT_MIN_US, PAT_MAX_US);
  pat_result_t res;
  uint32_t r = 1000000u;
  for (int k = 0; k < 8; k++, r += 800000u) {
    pat_add_r_peak(&p, r);
    const uint32_t jitter = (uint32_t)(k % 3) * 1000u;
    ppg_beat_t b = ppg_at(r + 200000u + jitter, r + 290000u + jitter);
    TEST_ASSERT_TRUE(pat_add_ppg_beat(&p, &b, &res));
    TEST_ASSERT_TRUE(res.foot_valid);
  }
  pat_add_r_peak(&p, r);
  ppg_beat_t b = ppg_at(r + 260000u, r + 350000u);
  TEST_ASSERT_TRUE(pat_add_ppg_beat(&p, &b, &res));
  TEST_ASSERT_FALSE(res.foot_valid);

  uint32_t foot, peak;
  TEST_ASSERT_TRUE(pat_median(&p, &foot, &peak));
  TEST_ASSERT_UINT32_WITHIN(2000u, 201000u, foot);
}

// ---------------------------------------------------- full pipeline ----

#define MAX_BEATS 256

typedef struct {
  double r[MAX_BEATS];        // R-wave centres (s)
  double ppg[MAX_BEATS];      // PPG systolic-peak centres (s)
  double foot[MAX_BEATS];     // true PPG fiducials (s)
  double peak[MAX_BEATS];
  int n;
} truth_t;

static dsp_config_t app_dsp_config(void)
{
  dsp_config_t c = {
      .ecg_fs = ECG_SAMPLE_RATE_HZ,
      .ecg_filter = {ECG_SAMPLE_RATE_HZ, ECG_SW_BANDPASS_ENABLE, ECG_HPF_HZ, ECG_LPF_HZ,
                     ECG_NOTCH_ENABLE, ECG_NOTCH_HZ, ECG_NOTCH_Q, ECG_DELAY_REF_HZ},
      .ppg_fs = PPG_SAMPLE_RATE_HZ,
      .ppg_dc_lpf_hz = PPG_DC_LPF_HZ,
      .ppg_bp_lo_hz = PPG_BP_LO_HZ,
      .ppg_bp_hi_hz = PPG_BP_HI_HZ,
      .ppg_timing_lpf_hz = PPG_TIMING_LPF_HZ,
      .ppg_delay_ref_hz = PPG_DELAY_REF_HZ,
      .ppg_finger_dc_min = PPG_FINGER_DC_MIN,
      .pat_min_us = PAT_MIN_US,
      .pat_max_us = PAT_MAX_US,
      .spo2_a = SPO2_COEF_A,
      .spo2_b = SPO2_COEF_B,
      .spo2_c = SPO2_COEF_C,
      .warmup_us = WARMUP_US,
      .warmup_beats = WARMUP_BEATS,
  };
  return c;
}

// PPG systolic peaks trail each R by `delay_s`.
static void make_truth(truth_t *t, double rr, double duration_s, double delay_s, uint32_t seed)
{
  synth_rng_t rng = {seed};
  t->n = synth_beat_times(t->r, MAX_BEATS, 0.5, 1.0 + duration_s, rr, rr, 0.04, &rng);
  for (int k = 0; k < t->n; k++) {
    t->ppg[k] = t->r[k] + delay_s;
  }
  for (int k = 0; k < t->n; k++) {
    synth_ppg_fiducials(t->ppg, t->n, k, &t->foot[k], &t->peak[k]);
  }
}

typedef struct {
  double ecg_contact_off_s;   // < 0: never
  double finger_off_s;        // < 0: never
  double red_ratio;           // ratio of ratios
  double ppg_noise;
  double ir_perfusion;        // IR perfusion with a finger on; 0 selects 0.01
} run_opts_t;

typedef struct {
  int beat_events;
  int pat_events;
  double pat_foot_max_err_ms;
  double pat_peak_max_err_ms;
  vitals_t v_mid;             // snapshot just before any contact change
  vitals_t v_end;
  bool hr_valid_before_warmup;
} run_result_t;

static int nearest(const double *arr, int n, double t)
{
  int best = 0;
  for (int k = 1; k < n; k++) {
    if (fabs(arr[k] - t) < fabs(arr[best] - t)) {
      best = k;
    }
  }
  return best;
}

static run_result_t run_pipeline(const truth_t *tr, double duration_s, run_opts_t o)
{
  static dsp_pipeline_t d;
  const dsp_config_t cfg = app_dsp_config();
  dsp_pipeline_init(&d, &cfg);
  run_result_t res = {0};

  const synth_ecg_noise_t nz = {0.3, 0.2, 0.02, 5243.0, 1.0};
  synth_rng_t ecg_rng = {1u}, red_rng = {2u}, ir_rng = {3u};
  const double r_offset = synth_ecg_r_offset();
  const double change_s = fmin(o.ecg_contact_off_s < 0 ? 1e9 : o.ecg_contact_off_s,
                               o.finger_off_s < 0 ? 1e9 : o.finger_off_s);

  int ie = 0, ip = 0;
  const double t0 = 1.0;
  bool mid_taken = false;
  for (;;) {
    const double te = t0 + ie / (double)ECG_SAMPLE_RATE_HZ;
    const double tp = t0 + ip / (double)PPG_SAMPLE_RATE_HZ;
    const double t = fmin(te, tp);
    if (t > t0 + duration_s) {
      break;
    }
    if (!mid_taken && t >= change_s) {
      dsp_pipeline_get_vitals(&d, &res.v_mid);
      mid_taken = true;
    }
    if (te <= tp) {
      const bool contact = o.ecg_contact_off_s < 0 || te < o.ecg_contact_off_s;
      dsp_pipeline_set_ecg_contact(&d, contact, (uint32_t)llround(te * 1e6));
      sample_t s = {(uint32_t)llround(te * 1e6), synth_ecg_counts(te, tr->r, tr->n, &nz, &ecg_rng)};
      dsp_pipeline_push_ecg(&d, &s);
      ie++;
    } else {
      const bool finger = o.finger_off_s < 0 || tp < o.finger_off_s;
      const double ir_dc = finger ? 100000.0 : 2000.0;
      const double red_dc = finger ? 80000.0 : 1500.0;
      const double perf = finger ? (o.ir_perfusion > 0.0 ? o.ir_perfusion : 0.01) : 0.0;
      const uint32_t t_us = (uint32_t)llround(tp * 1e6);
      sample_t red = {t_us, synth_ppg_counts(tp, tr->ppg, tr->n, red_dc, perf * o.red_ratio,
                                             o.ppg_noise, &red_rng)};
      sample_t ir = {t_us, synth_ppg_counts(tp, tr->ppg, tr->n, ir_dc, perf, o.ppg_noise, &ir_rng)};
      dsp_pipeline_push_ppg(&d, &red, &ir);
      ip++;
      if (tp < t0 + 2.0) {
        vitals_t v;
        dsp_pipeline_get_vitals(&d, &v);
        res.hr_valid_before_warmup |= (v.flags & VITALS_FLAG_HR_VALID) != 0;
      }
    }

    beat_event_t e;
    while (dsp_pipeline_pop_beat(&d, &e)) {
      res.beat_events++;
      if (!(e.flags & VITALS_FLAG_PAT_VALID)) {
        continue;
      }
      res.pat_events++;
      const int k = nearest(tr->r, tr->n, e.r_peak_t_us / 1e6 - r_offset);
      const double r_true = tr->r[k] + r_offset;
      const double fe = fabs(e.pat_foot_us / 1e6 - (tr->foot[k] - r_true)) * 1e3;
      const double pe = fabs(e.pat_peak_us / 1e6 - (tr->peak[k] - r_true)) * 1e3;
      if (fe > res.pat_foot_max_err_ms) res.pat_foot_max_err_ms = fe;
      if (pe > res.pat_peak_max_err_ms) res.pat_peak_max_err_ms = pe;
    }
  }
  dsp_pipeline_get_vitals(&d, &res.v_end);
  if (!mid_taken) {
    res.v_mid = res.v_end;
  }
  return res;
}

static void test_pipeline_pat_hr_pr_spo2(void)
{
  static truth_t tr;
  const double rr = 60.0 / 70.0;
  make_truth(&tr, rr, 60.0, 0.250, 1234u);
  run_opts_t o = {-1.0, -1.0, 0.6, 2.0};
  run_result_t r = run_pipeline(&tr, 60.0, o);

  const double r_offset = synth_ecg_r_offset();
  const int k = tr.n / 2;
  const double pat_foot_true_ms = (tr.foot[k] - tr.r[k] - r_offset) * 1e3;
  const double pat_peak_true_ms = (tr.peak[k] - tr.r[k] - r_offset) * 1e3;

  char msg[240];
  snprintf(msg, sizeof(msg),
           "beats=%d pat_events=%d | per-beat PAT err max foot %.2f peak %.2f ms | vitals HR %.1f "
           "PR %.1f SpO2 %.2f R %.3f PAT foot %u (true %.1f) peak %u (true %.1f) flags 0x%02X",
           r.beat_events, r.pat_events, r.pat_foot_max_err_ms, r.pat_peak_max_err_ms,
           r.v_end.hr_bpm, r.v_end.pr_bpm, r.v_end.spo2_pct, r.v_end.r_ratio,
           (unsigned)r.v_end.pat_foot_us, pat_foot_true_ms * 1e3, (unsigned)r.v_end.pat_peak_us,
           pat_peak_true_ms * 1e3, r.v_end.flags);
  TEST_MESSAGE(msg);

  TEST_ASSERT_FALSE(r.hr_valid_before_warmup);
  const uint8_t all = VITALS_FLAG_ECG_CONTACT | VITALS_FLAG_PPG_FINGER | VITALS_FLAG_HR_VALID |
                      VITALS_FLAG_PR_VALID | VITALS_FLAG_SPO2_VALID | VITALS_FLAG_PAT_VALID |
                      VITALS_FLAG_PI_VALID;
  TEST_ASSERT_EQUAL_HEX8(all, r.v_end.flags);
  // IR perfusion of 1 %: the bandpassed beat swing gives a PI of the same order.
  TEST_ASSERT_TRUE(r.v_end.pi_pct > 0.4f && r.v_end.pi_pct < 1.3f);

  TEST_ASSERT_TRUE(r.beat_events >= 60);
  TEST_ASSERT_TRUE(r.pat_events >= r.beat_events - 6);
  TEST_ASSERT_TRUE(r.pat_foot_max_err_ms <= 4.0);
  TEST_ASSERT_TRUE(r.pat_peak_max_err_ms <= 4.0);

  TEST_ASSERT_FLOAT_WITHIN(4.0, pat_foot_true_ms, r.v_end.pat_foot_us / 1e3);
  TEST_ASSERT_FLOAT_WITHIN(4.0, pat_peak_true_ms, r.v_end.pat_peak_us / 1e3);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 70.0f, r.v_end.hr_bpm);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 70.0f, r.v_end.pr_bpm);
  TEST_ASSERT_FLOAT_WITHIN(0.02f * 0.6f, 0.6f, r.v_end.r_ratio);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, spo2_from_ratio(SPO2_COEF_A, SPO2_COEF_B, SPO2_COEF_C, 0.6f),
                           r.v_end.spo2_pct);
}

static void test_pi_scales_with_perfusion_and_waits_for_warmup(void)
{
  static truth_t tr;
  make_truth(&tr, 0.8, 40.0, 0.250, 777u);
  run_opts_t lo = {-1.0, -1.0, 0.6, 2.0, 0.01};
  run_opts_t hi = {-1.0, -1.0, 0.6, 2.0, 0.03};
  run_result_t r_lo = run_pipeline(&tr, 40.0, lo);
  run_result_t r_hi = run_pipeline(&tr, 40.0, hi);

  TEST_ASSERT_TRUE(r_lo.v_end.flags & VITALS_FLAG_PI_VALID);
  TEST_ASSERT_TRUE(r_hi.v_end.flags & VITALS_FLAG_PI_VALID);
  char msg[100];
  snprintf(msg, sizeof(msg), "PI at 1 %% perfusion %.3f, at 3 %% %.3f", r_lo.v_end.pi_pct,
           r_hi.v_end.pi_pct);
  TEST_MESSAGE(msg);
  TEST_ASSERT_FLOAT_WITHIN(0.15f * 3.0f, 3.0f, r_hi.v_end.pi_pct / r_lo.v_end.pi_pct);

  // Not valid before the pipeline has warmed up (WARMUP_US / WARMUP_BEATS).
  run_result_t early = run_pipeline(&tr, 1.5, lo);
  TEST_ASSERT_FALSE(early.v_end.flags & VITALS_FLAG_PI_VALID);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, early.v_end.pi_pct);
}

static void test_contact_loss_clears_ecg_vitals(void)
{
  static truth_t tr;
  make_truth(&tr, 0.8, 40.0, 0.250, 555u);
  run_opts_t o = {30.0, -1.0, 0.6, 2.0};
  run_result_t r = run_pipeline(&tr, 40.0, o);

  TEST_ASSERT_TRUE(r.v_mid.flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_TRUE(r.v_mid.flags & VITALS_FLAG_PAT_VALID);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_ECG_CONTACT);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_PAT_VALID);
  TEST_ASSERT_TRUE(r.v_end.flags & VITALS_FLAG_PR_VALID);
  TEST_ASSERT_TRUE(r.v_end.flags & VITALS_FLAG_SPO2_VALID);
}

static void test_finger_removal_clears_ppg_vitals(void)
{
  static truth_t tr;
  make_truth(&tr, 0.8, 40.0, 0.250, 666u);
  run_opts_t o = {-1.0, 30.0, 0.6, 2.0};
  run_result_t r = run_pipeline(&tr, 40.0, o);

  TEST_ASSERT_TRUE(r.v_mid.flags & VITALS_FLAG_SPO2_VALID);
  TEST_ASSERT_TRUE(r.v_mid.flags & VITALS_FLAG_PI_VALID);
  TEST_ASSERT_TRUE(r.v_mid.pi_pct > 0.0f);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_PI_VALID);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, r.v_end.pi_pct);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_PPG_FINGER);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_PR_VALID);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_SPO2_VALID);
  TEST_ASSERT_FALSE(r.v_end.flags & VITALS_FLAG_PAT_VALID);
  TEST_ASSERT_TRUE(r.v_end.flags & VITALS_FLAG_HR_VALID);
}

// ------------------------------------------ HR must never freeze ----
// ECG-only runs with electrode contact reported throughout, so only the
// detector and the rate tracker decide whether HR stays valid.

typedef struct {
  double artifact_mv;   // 6 Hz motion-artifact burst at 20.0-20.4 s (0 = none)
  double flat_from_s;   // ECG replaced by a flat line in [flat_from_s, flat_to_s)
  double flat_to_s;
} ecg_only_opts_t;

// Beats every rr1 until switch_s, then every rr2.
static int two_rates(double *r, int max, double rr1, double switch_s, double rr2, double end_s)
{
  int n = 0;
  for (double t = 1.2; t < switch_s && n < max; t += rr1) r[n++] = t;
  for (double t = r[n - 1] + rr2; t < end_s && n < max; t += rr2) r[n++] = t;
  return n;
}

// Fills out[k] with the vitals at check_s[k] (ascending).
static void run_ecg_only(const double *r, int n, double duration_s, ecg_only_opts_t o,
                         const double *check_s, vitals_t *out, int n_check)
{
  static dsp_pipeline_t d;
  const dsp_config_t cfg = app_dsp_config();
  dsp_pipeline_init(&d, &cfg);
  const synth_ecg_noise_t nz = {0.3, 0.2, 0.02, 2621.0, 1.0};  // ECG_GAIN_VV = 20
  synth_rng_t rng = {77u};
  int k = 0;
  for (int i = 0;; i++) {
    const double t = 1.0 + i / (double)ECG_SAMPLE_RATE_HZ;
    if (t > 1.0 + duration_s) break;
    int32_t counts = synth_ecg_counts(t, r, n, &nz, &rng);
    if (t >= 20.0 && t < 20.4) {
      counts += (int32_t)lround(o.artifact_mv * nz.counts_per_mv * sin(2.0 * M_PI * 6.0 * (t - 20.0)));
    }
    if (t >= o.flat_from_s && t < o.flat_to_s) {
      counts = 0;
    }
    sample_t s = {(uint32_t)llround(t * 1e6), counts};
    dsp_pipeline_push_ecg(&d, &s);
    beat_event_t e;
    while (dsp_pipeline_pop_beat(&d, &e)) {
    }
    while (k < n_check && t >= check_s[k]) {
      dsp_pipeline_get_vitals(&d, &out[k++]);
    }
  }
}

// A large artifact (a bump of the ring) used to lift the detector's signal
// level so far that real beats never crossed the threshold again, leaving HR
// frozen at its pre-artifact value and still flagged valid.
static void test_hr_recovers_after_motion_artifact(void)
{
  static double r[256];
  const int n = two_rates(r, 256, 1.0, 20.0, 60.0 / 90.0, 62.0);
  const double check[] = {19.5, 60.5};
  vitals_t v[2];
  run_ecg_only(r, n, 60.0, (ecg_only_opts_t){10.0, -1.0, -1.0}, check, v, 2);

  TEST_ASSERT_TRUE(v[0].flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 60.0f, v[0].hr_bpm);
  TEST_ASSERT_TRUE(v[1].flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 90.0f, v[1].hr_bpm);
}

// When beats stop (signal lost while contact is still reported) HR must go
// invalid instead of repeating the last median, and when beats return the
// reported rate must be the new one, not a blend with the old history.
static void test_hr_expires_when_beats_stop(void)
{
  static double r[256];
  const int n = two_rates(r, 256, 60.0 / 70.0, 20.0, 60.0 / 90.0, 62.0);
  const double check[] = {19.5, 30.0, 60.5};
  vitals_t v[3];
  run_ecg_only(r, n, 60.0, (ecg_only_opts_t){0.0, 20.0, 35.0}, check, v, 3);

  TEST_ASSERT_TRUE(v[0].flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 70.0f, v[0].hr_bpm);
  TEST_ASSERT_FALSE(v[1].flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_TRUE(v[2].flags & VITALS_FLAG_HR_VALID);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 90.0f, v[2].hr_bpm);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_median_and_mad);
  RUN_TEST(test_rate_tracker);
  RUN_TEST(test_pat_matches_latest_r_in_window);
  RUN_TEST(test_pat_flags_outliers);
  RUN_TEST(test_pipeline_pat_hr_pr_spo2);
  RUN_TEST(test_pi_scales_with_perfusion_and_waits_for_warmup);
  RUN_TEST(test_contact_loss_clears_ecg_vitals);
  RUN_TEST(test_finger_removal_clears_ppg_vitals);
  RUN_TEST(test_hr_recovers_after_motion_artifact);
  RUN_TEST(test_hr_expires_when_beats_stop);
  return UNITY_END();
}
