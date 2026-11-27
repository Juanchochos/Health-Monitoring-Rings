// Needs a jumper wire from GPIO 25 (PIN_TEST_DRIVE) to GPIO 33 (PIN_TEST_SENSE).
#include <Arduino.h>
#include <unity.h>

#include "ble_sink.h"
#include "board_config.h"
#include "hal_irq.h"
#include "hal_timestamp.h"

namespace {

constexpr int kEdges = 1000;
constexpr uint32_t kEdgeTimeoutUs = 1000;
constexpr uint32_t kMaxAvgLatencyUs = 20;
constexpr uint32_t kMaxLatencyUs = 50;

volatile uint32_t g_edge_t = 0;
volatile uint32_t g_edge_count = 0;

void IRAM_ATTR on_edge(uint32_t t_edge_us)
{
  g_edge_t = t_edge_us;
  g_edge_count = g_edge_count + 1;
}

struct LatencyResult {
  uint32_t missed;
  uint32_t avg_us;
  uint32_t max_us;
  int32_t min_us;
};

// Drive the jumper low kEdges times. t0 is read just before the write, so
// latency = ISR timestamp - t0 includes the digitalWrite itself.
LatencyResult measure_edges()
{
  LatencyResult r = {0, 0, 0, INT32_MAX};
  uint64_t sum = 0;
  uint32_t seen = 0;
  for (int i = 0; i < kEdges; i++) {
    digitalWrite(PIN_TEST_DRIVE, HIGH);
    delayMicroseconds(200);
    const uint32_t before = g_edge_count;
    const uint32_t t0 = hal_timestamp_now_us();
    digitalWrite(PIN_TEST_DRIVE, LOW);
    while (g_edge_count == before && hal_timestamp_now_us() - t0 < kEdgeTimeoutUs) {
    }
    if (g_edge_count == before) {
      r.missed++;
      continue;
    }
    const int32_t lat = (int32_t)(g_edge_t - t0);
    if (lat < r.min_us) {
      r.min_us = lat;
    }
    if (lat > 0 && (uint32_t)lat > r.max_us) {
      r.max_us = (uint32_t)lat;
    }
    sum += (uint32_t)(lat > 0 ? lat : 0);
    seen++;
    delayMicroseconds(200);
  }
  r.avg_us = seen ? (uint32_t)(sum / seen) : 0;
  return r;
}

void check_latency(const LatencyResult &r)
{
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, r.missed, "edges missed");
  TEST_ASSERT_TRUE_MESSAGE(r.min_us >= 0, "timestamp earlier than the edge");
  TEST_ASSERT_LESS_THAN_UINT32(kMaxAvgLatencyUs, r.avg_us);
  TEST_ASSERT_LESS_THAN_UINT32(kMaxLatencyUs, r.max_us);
}

}  // namespace

void setUp(void)
{
  pinMode(PIN_TEST_DRIVE, OUTPUT);
  digitalWrite(PIN_TEST_DRIVE, HIGH);
  delay(2);
}

void tearDown(void)
{
  hal_irq_detach(PIN_TEST_SENSE);
}

static void test_attach_rejects_bad_arguments(void)
{
  TEST_ASSERT_FALSE(hal_irq_attach_timestamped(HAL_IRQ_MAX_SLOTS, PIN_TEST_SENSE, on_edge));
  TEST_ASSERT_FALSE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, nullptr));
}

static void test_jumper_is_present(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  digitalWrite(PIN_TEST_DRIVE, LOW);
  delayMicroseconds(50);
  TEST_ASSERT_TRUE_MESSAGE(hal_irq_pin_is_low(PIN_TEST_SENSE), "jumper GPIO25-GPIO33 missing");
  digitalWrite(PIN_TEST_DRIVE, HIGH);
  delayMicroseconds(50);
  TEST_ASSERT_FALSE(hal_irq_pin_is_low(PIN_TEST_SENSE));
}

static void test_no_edges_while_line_idles_high(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const uint32_t before = g_edge_count;
  delay(100);
  TEST_ASSERT_EQUAL_UINT32(before, g_edge_count);
}

static void test_edges_timestamped_idle(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const LatencyResult r = measure_edges();
  printf("idle: avg %lu us, max %lu us, missed %lu\n", (unsigned long)r.avg_us,
         (unsigned long)r.max_us, (unsigned long)r.missed);
  check_latency(r);
}

// Bluetooth runs on core 0 and the GPIO ISR on core 1, so advertising must not
// move the latency budget.
static void test_edges_timestamped_while_ble_advertises(void)
{
  static BleSink sink(false);
  TEST_ASSERT_TRUE(sink.begin());
  delay(500);
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const LatencyResult r = measure_edges();
  printf("ble: avg %lu us, max %lu us, missed %lu\n", (unsigned long)r.avg_us,
         (unsigned long)r.max_us, (unsigned long)r.missed);
  check_latency(r);
}

void setup()
{
  delay(2000);
  hal_timestamp_init();
  UNITY_BEGIN();
  RUN_TEST(test_attach_rejects_bad_arguments);
  RUN_TEST(test_jumper_is_present);
  RUN_TEST(test_no_edges_while_line_idles_high);
  RUN_TEST(test_edges_timestamped_idle);
  RUN_TEST(test_edges_timestamped_while_ble_advertises);
  UNITY_END();
}

void loop() {}
