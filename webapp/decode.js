// Decoders for every BLE characteristic the CardioRing firmware publishes.
// They mirror the encoders in lib/protocol/ble_payload.c byte for byte; all
// integers are little-endian. Each decoder takes a DataView (what Web
// Bluetooth hands to 'characteristicvaluechanged' listeners).

// VITALS_FLAG_* from lib/dsp/vitals.h.
export const FLAG = Object.freeze({
  ECG_CONTACT: 0x01,
  PPG_FINGER: 0x02,
  HR_VALID: 0x04,
  PR_VALID: 0x08,
  SPO2_VALID: 0x10,
  PAT_VALID: 0x20,
  PI_VALID: 0x40,
});

const HRM_FLAG_HR_U16 = 0x01;
const HRM_FLAG_CONTACT_DETECT = 0x02;
const HRM_FLAG_CONTACT_SUPPORT = 0x04;
const HRM_FLAG_ENERGY_PRESENT = 0x08;
const HRM_FLAG_RR_PRESENT = 0x10;

// Custom notifications start with a u16 sequence number (see SeqTracker in
// link.js); the standard 0x2A37 / 0x2A5F characteristics have none.
export const BEAT_LEN = 19;
export const STATUS_LEN = 23;
// Firmware before the perfusion index sent 21 bytes; those still decode, with piPct null.
export const STATUS_LEN_NO_PI = 21;
export const RAW_HEADER_LEN = 3;
export const RAW_RECORD_LEN = 16;
export const PING_LEN = 8;

// IEEE 11073-20601 SFLOAT: 4-bit signed exponent, 12-bit signed mantissa.
// NaN, NRes, +/-INFINITY and the reserved value all decode to NaN.
export function decodeSfloat(raw) {
  const mantissaBits = raw & 0x0fff;
  if (mantissaBits >= 0x07fe && mantissaBits <= 0x0802) {
    return NaN;
  }
  const mantissa = mantissaBits >= 0x0800 ? mantissaBits - 0x1000 : mantissaBits;
  const expBits = (raw >> 12) & 0x0f;
  const exponent = expBits >= 0x08 ? expBits - 0x10 : expBits;
  // Round away float noise such as 97.50000000000001.
  return Number((mantissa * 10 ** exponent).toPrecision(6));
}

// Heart Rate Measurement (0x2A37).
export function decodeHrm(dv) {
  const flags = dv.getUint8(0);
  let off = 1;
  let hrBpm;
  if (flags & HRM_FLAG_HR_U16) {
    hrBpm = dv.getUint16(off, true);
    off += 2;
  } else {
    hrBpm = dv.getUint8(off);
    off += 1;
  }
  if (flags & HRM_FLAG_ENERGY_PRESENT) {
    off += 2;
  }
  const rrMs = [];
  if (flags & HRM_FLAG_RR_PRESENT) {
    for (; off + 2 <= dv.byteLength; off += 2) {
      rrMs.push((dv.getUint16(off, true) * 1000) / 1024);
    }
  }
  return {
    hrBpm,
    contactSupported: (flags & HRM_FLAG_CONTACT_SUPPORT) !== 0,
    contactDetected: (flags & HRM_FLAG_CONTACT_DETECT) !== 0,
    rrMs,
  };
}

// PLX Continuous Measurement (0x2A5F): flags, SpO2 and pulse rate (SFLOAT).
// The firmware sets no optional fields, so anything after them is ignored.
export function decodePlxContinuous(dv) {
  return {
    flags: dv.getUint8(0),
    spo2Pct: decodeSfloat(dv.getUint16(1, true)),
    prBpm: decodeSfloat(dv.getUint16(3, true)),
  };
}

function requireLength(dv, len, what) {
  if (dv.byteLength < len) {
    throw new RangeError(
      `${what} payload is ${dv.byteLength} bytes, expected ${len} (firmware older than this web app?)`,
    );
  }
}

// Custom beat/PAT characteristic (...0002). Device times in microseconds.
export function decodeBeat(dv) {
  requireLength(dv, BEAT_LEN, 'beat');
  return {
    seq: dv.getUint16(0, true),
    rPeakUs: dv.getUint32(2, true),
    rrUs: dv.getUint32(6, true),
    patFootUs: dv.getUint32(10, true),
    patPeakUs: dv.getUint32(14, true),
    flags: dv.getUint8(18),
  };
}

// Custom status characteristic (...0003).
export function decodeStatus(dv) {
  requireLength(dv, STATUS_LEN_NO_PI, 'status');
  const flags = dv.getUint8(2);
  // Perfusion index (IR AC/DC, %): u16 in 0.01 %, meaningful only with PI_VALID.
  const piPct =
    dv.byteLength >= STATUS_LEN && (flags & FLAG.PI_VALID) !== 0 ? dv.getUint16(21, true) / 100 : null;
  return {
    seq: dv.getUint16(0, true),
    flags,
    ecgFifoOverflows: dv.getUint32(3, true),
    ppgFifoOverflows: dv.getUint32(7, true),
    rbOverflows: dv.getUint32(11, true),
    gaps: dv.getUint32(15, true),
    i2cErrors: dv.getUint16(19, true),
    piPct,
  };
}

// Custom raw characteristic (...0004): seq, count, then count x
// {u32 timestamp_us, i32 ecg, i32 red, i32 ir}. PPG values are the most recent
// PPG sample held alongside each ECG sample.
export function decodeRaw(dv) {
  requireLength(dv, RAW_HEADER_LEN, 'raw');
  const seq = dv.getUint16(0, true);
  const count = dv.getUint8(2);
  const available = Math.floor((dv.byteLength - RAW_HEADER_LEN) / RAW_RECORD_LEN);
  const n = Math.min(count, available);
  const records = new Array(n);
  for (let i = 0; i < n; i++) {
    const off = RAW_HEADER_LEN + i * RAW_RECORD_LEN;
    records[i] = {
      tUs: dv.getUint32(off, true),
      ecg: dv.getInt32(off + 4, true),
      red: dv.getInt32(off + 8, true),
      ir: dv.getInt32(off + 12, true),
    };
  }
  return { seq, records };
}

// Custom ping characteristic (...0005). The request is a u32 token; the echo
// carries the token and the device clock at the moment it answered.
export function encodePingRequest(token) {
  const out = new Uint8Array(4);
  new DataView(out.buffer).setUint32(0, token >>> 0, true);
  return out;
}

export function decodePing(dv) {
  requireLength(dv, PING_LEN, 'ping');
  return { token: dv.getUint32(0, true), deviceUs: dv.getUint32(4, true) };
}

// Extends the device's 32-bit microsecond clock (wraps every ~71.6 min) to a
// monotonic JS number. One instance must be shared by every characteristic,
// since they all use the same device clock. Timestamps slightly older than
// the newest one seen (beat events arrive about a beat late) map correctly.
export class TimestampUnwrapper {
  constructor() {
    this.latest = null;
  }

  reset() {
    this.latest = null;
  }

  unwrap(t32) {
    if (this.latest === null) {
      this.latest = t32;
      return t32;
    }
    const low = this.latest % 0x100000000;
    const delta = (t32 - low) | 0; // signed 32-bit difference
    const ext = this.latest + delta;
    if (ext > this.latest) {
      this.latest = ext;
    }
    return ext;
  }
}
