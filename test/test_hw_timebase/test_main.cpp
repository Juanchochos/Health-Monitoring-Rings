#include <Arduino.h>
#include <esp_timer.h>
#include <unity.h>

#include "hal_timestamp.h"

void setUp(void) {}
void tearDown(void) {}

static void test_now_matches_esp_timer(void)
{
  const uint32_t a = hal_timestamp_now_us();
  const uint32_t b = (uint32_t)esp_timer_get_time();
  TEST_ASSERT_UINT32_WITHIN(5, 0, b - a);
}

static void test_now_never_goes_backwards(void)
{
  uint32_t prev = hal_timestamp_now_us();
  uint32_t backwards = 0;
  for (int i = 0; i < 200000; i++) {
    const uint32_t t = hal_timestamp_now_us();
    if ((int32_t)(t - prev) < 0) {
      backwards++;
    }
    prev = t;
  }
  TEST_ASSERT_EQUAL_UINT32(0, backwards);
}

// The CPU cycle counter is an independent counter; over 1 s the two must agree
// to 0.1 %. CCOUNT wraps after 2^32 cycles (17.9 s at 240 MHz).
static void test_rate_is_1mhz_against_cpu_cycles(void)
{
  const uint32_t mhz = getCpuFrequencyMhz();
  const uint32_t c0 = ESP.getCycleCount();
  const uint32_t t0 = hal_timestamp_now_us();
  delay(1000);
  const uint32_t c1 = ESP.getCycleCount();
  const uint32_t t1 = hal_timestamp_now_us();
  const float cycles_us = (float)(c1 - c0) / (float)mhz;
  const float ts_us = (float)(t1 - t0);
  TEST_ASSERT_FLOAT_WITHIN(cycles_us * 0.001f, cycles_us, ts_us);
}

void setup()
{
  delay(2000);  // let the serial monitor attach
  hal_timestamp_init();
  UNITY_BEGIN();
  RUN_TEST(test_now_matches_esp_timer);
  RUN_TEST(test_now_never_goes_backwards);
  RUN_TEST(test_rate_is_1mhz_against_cpu_cycles);
  UNITY_END();
}

void loop() {}
