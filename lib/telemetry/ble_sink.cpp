#include "ble_sink.h"

#include <NimBLEDevice.h>
#include <math.h>

#include "app_config.h"
#include "board_config.h"
#include "hal_timestamp.h"

// Keep Bluetooth off the application core. The controller core comes from the
// prebuilt Arduino sdkconfig, the host task core from NimBLE's nimconfig.h,
// and the loop (telemetry) task core from the Arduino core.
static_assert(BLE_CORE != APP_CORE, "Bluetooth must not share the application core");
static_assert(CONFIG_BTDM_CTRL_PINNED_TO_CORE == BLE_CORE,
              "BT controller task is not on BLE_CORE");
static_assert(CONFIG_BT_NIMBLE_PINNED_TO_CORE == BLE_CORE,
              "NimBLE host task is not on BLE_CORE");
static_assert(CONFIG_ARDUINO_RUNNING_CORE == APP_CORE,
              "Arduino loop() (telemetry task) is not on APP_CORE");

namespace {

// Custom base 4f9a0000-7c1e-4b6d-9a2f-3e8c5d1b7a60; the low 16 bits of the
// first field are the short id.
const char *const kUuidService = "4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidBeat = "4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidStatus = "4f9a0003-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidRaw = "4f9a0004-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidPing = "4f9a0005-7c1e-4b6d-9a2f-3e8c5d1b7a60";

constexpr uint16_t kUuidHrs = 0x180D;
constexpr uint16_t kUuidHrm = 0x2A37;
constexpr uint16_t kUuidBsl = 0x2A38;
constexpr uint16_t kUuidPlx = 0x1822;
constexpr uint16_t kUuidPlxCont = 0x2A5F;
constexpr uint16_t kUuidPlxFeat = 0x2A60;

constexpr uint8_t kBodySensorFinger = 3;
constexpr uint16_t kRawMtu = 247;
constexpr uint16_t kRawDataLen = 251;  // link-layer payload octets (Data Length Extension)
constexpr uint32_t kHrmKeepaliveMs = 2000;

NimBLEServer *g_server = nullptr;
NimBLECharacteristic *g_hrm = nullptr;
NimBLECharacteristic *g_plx_cont = nullptr;
NimBLECharacteristic *g_beat = nullptr;
NimBLECharacteristic *g_status = nullptr;
NimBLECharacteristic *g_raw = nullptr;
NimBLECharacteristic *g_ping = nullptr;

volatile uint16_t g_conn_hdl = BLE_HS_CONN_HANDLE_NONE;
bool g_raw_enabled = false;

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *server, ble_gap_conn_desc *desc) override
  {
    g_conn_hdl = desc->conn_handle;
    if (g_raw_enabled) {
      server->setDataLen(desc->conn_handle, kRawDataLen);
    }
  }

  void onDisconnect(NimBLEServer *server, ble_gap_conn_desc *desc) override
  {
    if (desc->conn_handle == g_conn_hdl) {
      g_conn_hdl = BLE_HS_CONN_HANDLE_NONE;
    }
  }
};

ServerCallbacks g_server_callbacks;

// Echoes each ping token with the device time. Runs in the NimBLE host task
// (BLE_CORE), so answering never waits on the acquisition or DSP tasks.
// NimBLE calls both onWrite overloads; only this one is overridden.
class PingCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, ble_gap_conn_desc *desc) override
  {
    const uint32_t t_us = hal_timestamp_now_us();
    const NimBLEAttValue v = c->getValue();
    uint32_t token;
    if (!ble_ping_request_decode(v.data(), v.size(), &token)) {
      return;
    }
    uint8_t buf[BLE_PING_LEN];
    ble_ping_encode(buf, token, t_us);
    c->notify(buf, sizeof(buf));
  }
};

PingCallbacks g_ping_callbacks;

bool connected() { return g_conn_hdl != BLE_HS_CONN_HANDLE_NONE; }

bool subscribed(NimBLECharacteristic *c) { return c != nullptr && c->getSubscribedCount() > 0; }

void notify(NimBLECharacteristic *c, const uint8_t *buf, size_t len)
{
  c->setValue(buf, len);
  c->notify();
}

}  // namespace

bool BleSink::begin()
{
  g_raw_enabled = raw_enabled_;
  NimBLEDevice::init(BLE_DEVICE_NAME);
  if (raw_enabled_) {
    NimBLEDevice::setMTU(kRawMtu);
  }
  g_server = NimBLEDevice::createServer();
  g_server->setCallbacks(&g_server_callbacks, false);

  NimBLEService *hrs = g_server->createService(NimBLEUUID(kUuidHrs));
  g_hrm = hrs->createCharacteristic(NimBLEUUID(kUuidHrm), NIMBLE_PROPERTY::NOTIFY,
                                    BLE_HRM_MAX_LEN);
  NimBLECharacteristic *bsl =
      hrs->createCharacteristic(NimBLEUUID(kUuidBsl), NIMBLE_PROPERTY::READ, 1);
  bsl->setValue(&kBodySensorFinger, 1);

  NimBLEService *plx = g_server->createService(NimBLEUUID(kUuidPlx));
  g_plx_cont = plx->createCharacteristic(NimBLEUUID(kUuidPlxCont), NIMBLE_PROPERTY::NOTIFY,
                                         BLE_PLX_CONT_LEN);
  NimBLECharacteristic *plx_feat = plx->createCharacteristic(
      NimBLEUUID(kUuidPlxFeat), NIMBLE_PROPERTY::READ, BLE_PLX_FEATURES_LEN);
  uint8_t feat[BLE_PLX_FEATURES_LEN];
  ble_plx_features_encode(feat);
  plx_feat->setValue(feat, sizeof(feat));

  NimBLEService *cardio = g_server->createService(kUuidService);
  g_beat = cardio->createCharacteristic(kUuidBeat, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY,
                                        BLE_BEAT_LEN);
  g_status = cardio->createCharacteristic(
      kUuidStatus, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, BLE_STATUS_LEN);
  if (raw_enabled_) {
    g_raw = cardio->createCharacteristic(kUuidRaw, NIMBLE_PROPERTY::NOTIFY, kRawMtu - 3);
  }
  g_ping = cardio->createCharacteristic(
      kUuidPing, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::NOTIFY,
      BLE_PING_LEN);
  g_ping->setCallbacks(&g_ping_callbacks);

  hrs->start();
  plx->start();
  cardio->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(NimBLEUUID(kUuidHrs));
  adv->addServiceUUID(NimBLEUUID(kUuidPlx));
  adv->addTxPower();
  adv->setScanResponse(true);  // device name goes in the scan response
  adv->setMinInterval(32);     // 20 ms (0.625 ms units)
  adv->setMaxInterval(244);    // 152.5 ms
  return adv->start();
}

void BleSink::notify_hrm(uint16_t hr_bpm, bool contact, uint32_t rr_us)
{
  if (!subscribed(g_hrm)) {
    return;
  }
  uint8_t buf[BLE_HRM_MAX_LEN];
  const uint16_t rr = ble_rr_to_1024(rr_us);
  const size_t len = ble_hrm_encode(buf, hr_bpm, contact, &rr, rr_us ? 1 : 0);
  notify(g_hrm, buf, len);
  last_hrm_ms_ = millis();
}

void BleSink::publish_vitals(const vitals_t &v)
{
  last_vitals_ = v;
  if (!connected()) {
    return;
  }
  if (subscribed(g_plx_cont)) {
    uint8_t buf[BLE_PLX_CONT_LEN];
    ble_plx_continuous_encode(buf, &v);
    notify(g_plx_cont, buf, sizeof(buf));
  }
  // Without beats (no contact, warming up) keep the HR view current.
  if (millis() - last_hrm_ms_ >= kHrmKeepaliveMs) {
    const bool hr_ok = (v.flags & VITALS_FLAG_HR_VALID) != 0;
    notify_hrm(hr_ok ? (uint16_t)lroundf(v.hr_bpm) : 0,
               (v.flags & VITALS_FLAG_ECG_CONTACT) != 0, 0);
  }
}

void BleSink::publish_beat(const beat_event_t &b)
{
  // The sequence number advances only for notifications actually sent, so
  // the client sees a gap exactly when a sent notification never arrived.
  const bool send = connected() && subscribed(g_beat);
  uint8_t buf[BLE_BEAT_LEN];
  ble_beat_encode(buf, send ? seq_beat_++ : seq_beat_, &b);
  g_beat->setValue(buf, sizeof(buf));
  if (send) {
    g_beat->notify();
  }
  if (!connected()) {
    return;
  }
  if (b.flags & VITALS_FLAG_HR_VALID) {
    const float hr = (last_vitals_.flags & VITALS_FLAG_HR_VALID)
                         ? last_vitals_.hr_bpm
                         : (b.rr_us ? 60e6f / (float)b.rr_us : 0.0f);
    notify_hrm((uint16_t)lroundf(hr), (b.flags & VITALS_FLAG_ECG_CONTACT) != 0, b.rr_us);
  }
}

void BleSink::publish_status(const telemetry_status_t &s)
{
  const bool send = connected() && subscribed(g_status);
  uint8_t buf[BLE_STATUS_LEN];
  ble_status_encode(buf, send ? seq_status_++ : seq_status_, &s);
  g_status->setValue(buf, sizeof(buf));
  if (send) {
    g_status->notify();
  }
}

bool BleSink::wants_raw() const
{
  return raw_enabled_ && connected() && subscribed(g_raw);
}

void BleSink::publish_raw(const raw_record_t &r)
{
  if (!raw_enabled_ || g_raw == nullptr) {
    raw_count_ = 0;
    return;
  }
  const uint16_t hdl = g_conn_hdl;
  if (hdl == BLE_HS_CONN_HANDLE_NONE) {
    raw_count_ = 0;
    return;
  }
  const uint16_t mtu = g_server->getPeerMTU(hdl);
  const size_t per_packet = mtu > 3 ? ble_raw_records_per_packet(mtu - 3) : 0;
  // A 23-byte MTU would need one notification per sample; wait for the
  // larger MTU requested on connect instead.
  if (per_packet < 4) {
    return;
  }
  raw_pending_[raw_count_++] = r;
  if (raw_count_ >= per_packet || raw_count_ >= kRawMaxRecords) {
    static_assert(BLE_RAW_HEADER_LEN + kRawMaxRecords * BLE_RAW_RECORD_LEN <= kRawMtu - 3,
                  "a full raw packet must fit the requested MTU");
    uint8_t buf[BLE_RAW_HEADER_LEN + kRawMaxRecords * BLE_RAW_RECORD_LEN];
    const size_t len = ble_raw_encode(buf, seq_raw_++, raw_pending_, raw_count_);
    notify(g_raw, buf, len);
    raw_count_ = 0;
  }
}
