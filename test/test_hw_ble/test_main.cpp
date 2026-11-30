#include <Arduino.h>
#include <NimBLEDevice.h>
#include <unity.h>

#include "ble_sink.h"
#include "board_config.h"

namespace {

BleSink g_sink(false);

NimBLEService *service(const NimBLEUUID &uuid)
{
  return NimBLEDevice::getServer()->getServiceByUUID(uuid);
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_begin_starts_advertising(void)
{
  TEST_ASSERT_TRUE(g_sink.begin());
  TEST_ASSERT_TRUE(NimBLEDevice::getAdvertising()->isAdvertising());
}

// Runs after begin(): the NimBLE host task exists once the stack is up.
static void test_bluetooth_is_on_its_own_core(void)
{
  TaskHandle_t host = xTaskGetHandle("nimble_host");
  TEST_ASSERT_NOT_NULL(host);
  TEST_ASSERT_EQUAL(BLE_CORE, xTaskGetAffinity(host));
  // setup() runs in Arduino's loop task, which is the Phase 4 telemetry task.
  TEST_ASSERT_EQUAL(APP_CORE, xTaskGetAffinity(xTaskGetCurrentTaskHandle()));
  TEST_ASSERT_NOT_EQUAL(BLE_CORE, APP_CORE);
}

static void test_standard_services_exist(void)
{
  NimBLEService *hrs = service(NimBLEUUID((uint16_t)0x180D));
  TEST_ASSERT_NOT_NULL(hrs);
  TEST_ASSERT_NOT_NULL(hrs->getCharacteristic(NimBLEUUID((uint16_t)0x2A37)));
  NimBLEService *plx = service(NimBLEUUID((uint16_t)0x1822));
  TEST_ASSERT_NOT_NULL(plx);
  TEST_ASSERT_NOT_NULL(plx->getCharacteristic(NimBLEUUID((uint16_t)0x2A5F)));
  TEST_ASSERT_NOT_NULL(plx->getCharacteristic(NimBLEUUID((uint16_t)0x2A60)));
}

static void test_body_sensor_location_is_finger(void)
{
  NimBLECharacteristic *bsl =
      service(NimBLEUUID((uint16_t)0x180D))->getCharacteristic(NimBLEUUID((uint16_t)0x2A38));
  TEST_ASSERT_NOT_NULL(bsl);
  NimBLEAttValue v = bsl->getValue();
  TEST_ASSERT_EQUAL(1, v.size());
  TEST_ASSERT_EQUAL_UINT8(3, v.data()[0]);
}

static void test_custom_service_exists(void)
{
  NimBLEService *cardio = service(NimBLEUUID("4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60"));
  TEST_ASSERT_NOT_NULL(cardio);
  TEST_ASSERT_NOT_NULL(cardio->getCharacteristic(NimBLEUUID("4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60")));
  TEST_ASSERT_NOT_NULL(cardio->getCharacteristic(NimBLEUUID("4f9a0003-7c1e-4b6d-9a2f-3e8c5d1b7a60")));
  NimBLECharacteristic *ping = cardio->getCharacteristic(NimBLEUUID("4f9a0005-7c1e-4b6d-9a2f-3e8c5d1b7a60"));
  TEST_ASSERT_NOT_NULL(ping);
  TEST_ASSERT_TRUE(ping->getProperties() & NIMBLE_PROPERTY::WRITE_NR);
  TEST_ASSERT_TRUE(ping->getProperties() & NIMBLE_PROPERTY::NOTIFY);
}

static void test_publish_without_central_is_safe_and_updates_beat(void)
{
  vitals_t v = {};
  g_sink.publish_vitals(v);
  beat_event_t b = {};
  b.rr_us = 800000;
  b.flags = VITALS_FLAG_HR_VALID;
  g_sink.publish_beat(b);
  telemetry_status_t st = {};
  g_sink.publish_status(st);
  TEST_ASSERT_FALSE(g_sink.wants_raw());

  NimBLECharacteristic *beat = service(NimBLEUUID("4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60"))
                                   ->getCharacteristic(NimBLEUUID("4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60"));
  TEST_ASSERT_EQUAL(BLE_BEAT_LEN, beat->getValue().size());
}

void setup()
{
  delay(2000);
  UNITY_BEGIN();
  RUN_TEST(test_begin_starts_advertising);
  RUN_TEST(test_bluetooth_is_on_its_own_core);
  RUN_TEST(test_standard_services_exist);
  RUN_TEST(test_body_sensor_location_is_finger);
  RUN_TEST(test_custom_service_exists);
  RUN_TEST(test_publish_without_central_is_safe_and_updates_beat);
  UNITY_END();
}

void loop() {}
