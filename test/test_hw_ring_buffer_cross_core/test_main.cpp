// Producer on core 0, consumer on core 1, through the same SPSC ring buffer the
// acquisition and DSP tasks use. Catches a missing memory fence as lost,
// reordered or torn samples.
#include <Arduino.h>
#include <unity.h>

#include "ring_buffer.h"

namespace {

constexpr uint32_t kCapacity = 256;  // small so the indices wrap many times
constexpr uint32_t kItems = 500000;
constexpr uint32_t kTimeoutMs = 10000;

sample_t g_storage[kCapacity];
ring_buffer_t g_rb;

int32_t pattern(uint32_t i) { return (int32_t)(i * 2654435761u); }

void producer(void *)
{
  for (uint32_t i = 0; i < kItems; i++) {
    while (rb_count(&g_rb) >= kCapacity) {
      taskYIELD();
    }
    const sample_t s = {i, pattern(i)};
    rb_push(&g_rb, &s);
  }
  vTaskDelete(nullptr);
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_cross_core_transfer_is_lossless_and_ordered(void)
{
  TEST_ASSERT_TRUE(rb_init(&g_rb, g_storage, kCapacity));
  TEST_ASSERT_EQUAL(pdPASS, xTaskCreatePinnedToCore(producer, "prod", 4096, nullptr, 1,
                                                     nullptr, 0));
  uint32_t expected = 0;
  uint32_t bad = 0;
  const uint32_t start = millis();
  while (expected < kItems && millis() - start < kTimeoutMs) {
    sample_t s;
    if (rb_pop(&g_rb, &s)) {
      if (s.timestamp_us != expected || s.raw_sample != pattern(expected)) {
        bad++;
      }
      expected++;
    }
  }
  printf("transferred %lu samples in %lu ms\n", (unsigned long)expected,
         (unsigned long)(millis() - start));
  TEST_ASSERT_EQUAL_UINT32(kItems, expected);
  TEST_ASSERT_EQUAL_UINT32(0, bad);
  TEST_ASSERT_EQUAL_UINT32(0, rb_overflows(&g_rb));
}

void setup()
{
  delay(2000);
  UNITY_BEGIN();
  RUN_TEST(test_cross_core_transfer_is_lossless_and_ordered);
  UNITY_END();
}

void loop() {}
