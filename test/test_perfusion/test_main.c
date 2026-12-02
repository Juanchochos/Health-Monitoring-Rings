#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <unity.h>

#include "../common/synth.h"
#include "perfusion.h"
#include "ppg_processor.h"

void setUp(void) {}
void tearDown(void) {}

static ppg_beat_t beat(float ac, float dc)
{
  ppg_beat_t b = {1000000u, 1100000u, ac, dc};
  return b;
}

static void test_needs_three_beats(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  float pi = -1.0f;
  TEST_ASSERT_FALSE(perfusion_get(&p, &pi));
  for (int k = 0; k < 3; k++) {
    const ppg_beat_t b = beat(2000.0f, 100000.0f);
    TEST_ASSERT_TRUE(perfusion_add(&p, &b));
    TEST_ASSERT_EQUAL(k >= 2, perfusion_get(&p, &pi));
  }
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 2.0f, pi);
}

static void test_value_is_ac_over_dc_in_percent(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  const ppg_beat_t b = beat(1250.0f, 100000.0f);
  for (int k = 0; k < 4; k++) {
    perfusion_add(&p, &b);
  }
  float pi;
  TEST_ASSERT_TRUE(perfusion_get(&p, &pi));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.25f, pi);
}

static void test_unusable_beats_are_ignored(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  const ppg_beat_t zero_ac = beat(0.0f, 100000.0f);
  const ppg_beat_t neg_ac = beat(-5.0f, 100000.0f);
  const ppg_beat_t zero_dc = beat(1000.0f, 0.0f);
  const ppg_beat_t nan_dc = beat(1000.0f, NAN);
  TEST_ASSERT_FALSE(perfusion_add(&p, &zero_ac));
  TEST_ASSERT_FALSE(perfusion_add(&p, &neg_ac));
  TEST_ASSERT_FALSE(perfusion_add(&p, &zero_dc));
  TEST_ASSERT_FALSE(perfusion_add(&p, &nan_dc));
  TEST_ASSERT_EQUAL_UINT8(0, p.count);
  TEST_ASSERT_FALSE(perfusion_get(&p, NULL));
}

static void test_median_rejects_outlier_beats(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  for (int k = 0; k < 8; k++) {
    const float ac = (k == 3) ? 20000.0f : 2000.0f;  // one motion-corrupted beat
    const ppg_beat_t b = beat(ac, 100000.0f);
    perfusion_add(&p, &b);
  }
  float pi;
  TEST_ASSERT_TRUE(perfusion_get(&p, &pi));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 2.0f, pi);
}

static void test_history_follows_recent_beats(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  const ppg_beat_t weak = beat(500.0f, 100000.0f);
  const ppg_beat_t strong = beat(3000.0f, 100000.0f);
  for (int k = 0; k < 8; k++) {
    perfusion_add(&p, &weak);
  }
  for (int k = 0; k < 8; k++) {
    perfusion_add(&p, &strong);
  }
  float pi;
  TEST_ASSERT_TRUE(perfusion_get(&p, &pi));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 3.0f, pi);
}

static void test_reset_clears(void)
{
  perfusion_t p;
  perfusion_reset(&p);
  const ppg_beat_t b = beat(2000.0f, 100000.0f);
  for (int k = 0; k < 5; k++) {
    perfusion_add(&p, &b);
  }
  TEST_ASSERT_TRUE(perfusion_get(&p, NULL));
  perfusion_reset(&p);
  TEST_ASSERT_FALSE(perfusion_get(&p, NULL));
}

// Median PI over a 60 s synthetic IR signal with the given perfusion, through
// the real ppg_processor.
static float synthetic_pi(double perfusion, double noise_counts, uint32_t seed)
{
  static double peaks[256];
  synth_rng_t rng = {seed};
  const int n = synth_beat_times(peaks, 256, 0.7, 62.0, 0.8, 0.8, 0.03, &rng);

  ppg_processor_config_t cfg = {100.0f, 0.3f, 0.5f, 5.0f, 8.0f, 1.5f, 2.0f};
  ppg_processor_t proc;
  ppg_processor_init(&proc, &cfg);
  perfusion_t p;
  perfusion_reset(&p);

  synth_rng_t noise = {seed + 1u};
  for (int i = 0; i < 6000; i++) {
    const double t = i / 100.0;
    const float raw = (float)synth_ppg_counts(t, peaks, n, 100000.0, perfusion, noise_counts, &noise);
    ppg_beat_t b;
    if (ppg_processor_process(&proc, raw, (uint32_t)llround(t * 1e6), &b)) {
      perfusion_add(&p, &b);
    }
  }
  float pi = -1.0f;
  TEST_ASSERT_TRUE_MESSAGE(perfusion_get(&p, &pi), "no PI from synthetic PPG");
  return pi;
}

static void test_end_to_end_scales_with_perfusion(void)
{
  const float pi1 = synthetic_pi(0.01, 20.0, 11u);
  const float pi2 = synthetic_pi(0.02, 20.0, 12u);
  const float pi3 = synthetic_pi(0.03, 20.0, 13u);
  char msg[120];
  snprintf(msg, sizeof(msg), "PI for 1/2/3 %% perfusion: %.3f %.3f %.3f", pi1, pi2, pi3);
  TEST_MESSAGE(msg);

  // The 0.5-5 Hz bandpass and beat shape lower PI relative to the absorption
  // amplitude, so the absolute value is checked loosely, the scaling tightly.
  TEST_ASSERT_TRUE(pi1 > 0.4f && pi1 < 1.3f);
  TEST_ASSERT_FLOAT_WITHIN(0.1f * 2.0f, 2.0f, pi2 / pi1);
  TEST_ASSERT_FLOAT_WITHIN(0.1f * 3.0f, 3.0f, pi3 / pi1);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_needs_three_beats);
  RUN_TEST(test_value_is_ac_over_dc_in_percent);
  RUN_TEST(test_unusable_beats_are_ignored);
  RUN_TEST(test_median_rejects_outlier_beats);
  RUN_TEST(test_history_follows_recent_beats);
  RUN_TEST(test_reset_clears);
  RUN_TEST(test_end_to_end_scales_with_perfusion);
  return UNITY_END();
}
