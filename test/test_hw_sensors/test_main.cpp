#include <Arduino.h>
#include <unity.h>

#include "acq_task.h"
#include "app_config.h"
#include "board_config.h"
#include "hal_timestamp.h"
#include "max30003/max30003.h"
#include "max30102/max30102.h"
#include "ring_buffer.h"
#include "sensor_setup.h"

namespace {

constexpr uint32_t kSettleMs = 1000;
constexpr uint32_t kWindowMs = 4000;

void drain(ring_buffer_t *rb)
{
  sample_t scratch[64];
  while (rb_pop_bulk(rb, scratch, 64) > 0) {
  }
}

void run_for(uint32_t ms)
{
  const uint32_t start = millis();
  while (millis() - start < ms) {
    drain(acq_rb_ecg());
    drain(acq_rb_ppg_red());
    drain(acq_rb_ppg_ir());
    delay(50);
  }
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_max30102_part_id(void)
{
  uint8_t part = 0, rev = 0;
  TEST_ASSERT_TRUE_MESSAGE(max30102_read_part_id(&part, &rev),
                           "no I2C ACK (check SDA=21, SCL=22, 3V3, GND, pull-ups)");
  TEST_ASSERT_EQUAL_HEX8(MAX30102_PART_ID_VALUE, part);
}

static void test_max30003_info(void)
{
  const uint32_t info = max30003_read_info();
  TEST_ASSERT_NOT_EQUAL_MESSAGE(0, info, "MISO stuck low or MAX30003 unpowered");
  TEST_ASSERT_NOT_EQUAL_MESSAGE(0xFFFFFF, info, "MISO stuck high: check CS=5, SCK=18, MISO=19");
}

static void test_both_sensors_configure(void)
{
  TEST_ASSERT_TRUE_MESSAGE(sensors_configure_ppg(), "MAX30102 config read-back mismatch");
  TEST_ASSERT_TRUE_MESSAGE(sensors_configure_ecg(), "MAX30003 config read-back mismatch");
}

static void test_interrupt_acquisition_rates(void)
{
  hal_timestamp_init();
  acq_init();
  TEST_ASSERT_TRUE(acq_start(nullptr));
  run_for(kSettleMs);
  acq_stats_t a;
  acq_get_stats(&a);
  run_for(kWindowMs);
  acq_stats_t b;
  acq_get_stats(&b);

  const float window_s = kWindowMs / 1000.0f;
  const float ecg_hz = (b.ecg_samples - a.ecg_samples) / window_s;
  const float ppg_hz = (b.ppg_samples - a.ppg_samples) / window_s;
  printf("ecg %.1f Hz (edges %lu, polled %lu, lat max %lu us) | ppg %.1f Hz (edges %lu, "
         "polled %lu, lat max %lu us)\n",
         ecg_hz, (unsigned long)(b.ecg_edges - a.ecg_edges),
         (unsigned long)(b.ecg_polled_reads - a.ecg_polled_reads),
         (unsigned long)b.ecg_latency_max_us, ppg_hz, (unsigned long)(b.ppg_edges - a.ppg_edges),
         (unsigned long)(b.ppg_polled_reads - a.ppg_polled_reads),
         (unsigned long)b.ppg_latency_max_us);

  TEST_ASSERT_FLOAT_WITHIN(ECG_SAMPLE_RATE_HZ * 0.02f, ECG_SAMPLE_RATE_HZ, ecg_hz);
  TEST_ASSERT_FLOAT_WITHIN(PPG_SAMPLE_RATE_HZ * 0.05f, PPG_SAMPLE_RATE_HZ, ppg_hz);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_fifo_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_fifo_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_rb_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_rb_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_gaps - a.ecg_gaps);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_gaps - a.ppg_gaps);
  TEST_ASSERT_EQUAL_UINT32(0, b.i2c_errors);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, b.ecg_polled_reads - a.ecg_polled_reads);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, b.ppg_polled_reads - a.ppg_polled_reads);
  TEST_ASSERT_FLOAT_WITHIN(1e6f / ECG_SAMPLE_RATE_HZ * 0.01f, 1e6f / ECG_SAMPLE_RATE_HZ,
                           b.ecg_period_us);
  TEST_ASSERT_FLOAT_WITHIN(1e6f / PPG_SAMPLE_RATE_HZ * 0.05f, 1e6f / PPG_SAMPLE_RATE_HZ,
                           b.ppg_period_us);
}

void setup()
{
  delay(2000);
  max30003_init_bus();
  max30102_init_bus();
  UNITY_BEGIN();
  RUN_TEST(test_max30102_part_id);
  RUN_TEST(test_max30003_info);
  RUN_TEST(test_both_sensors_configure);
  RUN_TEST(test_interrupt_acquisition_rates);
  UNITY_END();
}

void loop() {}
