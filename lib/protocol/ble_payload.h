#pragma once

// Byte-exact encoders for every BLE characteristic. Plain C with no
// Arduino/NimBLE dependency so they are covered by host tests.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "telemetry_types.h"
#include "vitals.h"

#ifdef __cplusplus
extern "C" {
#endif

// IEEE 11073-20601 16-bit SFLOAT: 4-bit signed exponent, 12-bit signed
// mantissa. Non-finite values and out-of-range values encode as NaN.
#define SFLOAT_NAN 0x07FF
uint16_t sfloat_encode(float value, int8_t exponent);

// Heart Rate Measurement (0x2A37).
#define BLE_HRM_MAX_LEN 20
#define BLE_HRM_MAX_RR 4
uint16_t ble_rr_to_1024(uint32_t rr_us);
size_t ble_hrm_encode(uint8_t *out, uint16_t hr_bpm, bool contact, const uint16_t *rr_1024,
                      uint8_t n_rr);

// PLX Continuous Measurement (0x2A5F): flags + SpO2PR-Normal (two SFLOATs).
#define BLE_PLX_CONT_LEN 5
size_t ble_plx_continuous_encode(uint8_t *out, const vitals_t *v);

// PLX Features (0x2A60): no optional features.
#define BLE_PLX_FEATURES_LEN 2
size_t ble_plx_features_encode(uint8_t *out);

// Every custom notification starts with a u16 LE sequence number, one counter
// per characteristic, incremented for each notification actually sent. The
// receiver counts gaps as packets lost between the sender and itself (BLE
// stack buffers, the OS Bluetooth stack, disconnects); queue drops inside
// the firmware happen before numbering and are not included.
#define BLE_SEQ_LEN 2

// Custom beat/PAT characteristic: seq (u16), r_peak_t_us, rr_us,
// pat_foot_us, pat_peak_us (u32 LE each) and flags (u8).
#define BLE_BEAT_LEN 19
size_t ble_beat_encode(uint8_t *out, uint16_t seq, const beat_event_t *b);

// Custom status characteristic: seq (u16), flags (u8), ecg_fifo_ovf,
// ppg_fifo_ovf, rb_ovf, gaps (u32 LE each), i2c_errors (u16 LE) and
// pi_x100 (u16 LE, perfusion index in 0.01 %; valid when flags has PI_VALID).
#define BLE_STATUS_LEN 23
size_t ble_status_encode(uint8_t *out, uint16_t seq, const telemetry_status_t *s);

// Custom raw characteristic: seq (u16), count (u8), then `count` records of
// timestamp_us, ecg, red, ir (32-bit LE each).
#define BLE_RAW_HEADER_LEN 3
#define BLE_RAW_RECORD_LEN 16
size_t ble_raw_records_per_packet(uint16_t att_payload);
size_t ble_raw_encode(uint8_t *out, uint16_t seq, const raw_record_t *records, uint8_t count);

// Custom ping characteristic: the client writes a u32 token; the device
// notifies back token (u32) and its timestamp_us (u32) at the moment of the
// echo, on the same clock as every other timestamp. The client derives the
// round-trip time and the device-to-client clock offset from it.
#define BLE_PING_REQUEST_LEN 4
#define BLE_PING_LEN 8
bool ble_ping_request_decode(const uint8_t *in, size_t len, uint32_t *token);
size_t ble_ping_encode(uint8_t *out, uint32_t token, uint32_t t_us);

#ifdef __cplusplus
}
#endif
