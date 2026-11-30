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
});

const HRM_FLAG_HR_U16 = 0x01;
const HRM_FLAG_CONTACT_DETECT = 0x02;
const HRM_FLAG_CONTACT_SUPPORT = 0x04;
const HRM_FLAG_ENERGY_PRESENT = 0x08;
const HRM_FLAG_RR_PRESENT = 0x10;

export const BEAT_LEN = 17;
export const STATUS_LEN = 19;
export const RAW_RECORD_LEN = 16;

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

// Custom beat/PAT characteristic (...0002). Device times in microseconds.
export function decodeBeat(dv) {
  if (dv.byteLength < BEAT_LEN) {
    throw new RangeError(`beat payload is ${dv.byteLength} bytes, expected ${BEAT_LEN}`);
  }
  return {
    rPeakUs: dv.getUint32(0, true),
    rrUs: dv.getUint32(4, true),
    patFootUs: dv.getUint32(8, true),
    patPeakUs: dv.getUint32(12, true),
    flags: dv.getUint8(16),
  };
}

// Custom status characteristic (...0003).
export function decodeStatus(dv) {
  if (dv.byteLength < STATUS_LEN) {
    throw new RangeError(`status payload is ${dv.byteLength} bytes, expected ${STATUS_LEN}`);
  }
  return {
    flags: dv.getUint8(0),
    ecgFifoOverflows: dv.getUint32(1, true),
    ppgFifoOverflows: dv.getUint32(5, true),
    rbOverflows: dv.getUint32(9, true),
    gaps: dv.getUint32(13, true),
    i2cErrors: dv.getUint16(17, true),
  };
}

// Custom raw characteristic (...0004): count, then count x
// {u32 timestamp_us, i32 ecg, i32 red, i32 ir}. PPG values are the most recent
// PPG sample held alongside each ECG sample.
export function decodeRaw(dv) {
  const count = dv.getUint8(0);
  const available = Math.floor((dv.byteLength - 1) / RAW_RECORD_LEN);
  const n = Math.min(count, available);
  const records = new Array(n);
  for (let i = 0; i < n; i++) {
    const off = 1 + i * RAW_RECORD_LEN;
    records[i] = {
      tUs: dv.getUint32(off, true),
      ecg: dv.getInt32(off + 4, true),
      red: dv.getInt32(off + 8, true),
      ir: dv.getInt32(off + 12, true),
    };
  }
  return records;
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
