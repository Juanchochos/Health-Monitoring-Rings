// Run with: node --test   (from webapp/, no dependencies)
// Byte vectors are the ones the firmware's encoders are tested against in
// test/test_ble_payload/test_main.c, so both ends agree on the same bytes.

import assert from 'node:assert/strict';
import test from 'node:test';

import {
  FLAG,
  TimestampUnwrapper,
  decodeBeat,
  decodeHrm,
  decodePlxContinuous,
  decodeRaw,
  decodeSfloat,
  decodeStatus,
} from './decode.js';
import { BaselineRemover, GapAwareFilter, PpgDisplayFilter } from './filters.js';
import { Playhead } from './plot.js';

const view = (bytes) => new DataView(Uint8Array.from(bytes).buffer);

const le32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
const le16 = (v) => [v & 0xff, (v >>> 8) & 0xff];

test('SFLOAT', () => {
  assert.equal(decodeSfloat(0xf3cf), 97.5);
  assert.equal(decodeSfloat(0xf2bc), 70);
  assert.equal(decodeSfloat(0x0048), 72);
  assert.equal(decodeSfloat(0xf000 | (-5 & 0x0fff)), -0.5);
  for (const special of [0x07ff, 0x0800, 0x07fe, 0x0802, 0x0801]) {
    assert.ok(Number.isNaN(decodeSfloat(special)), special.toString(16));
  }
});

test('heart rate measurement', () => {
  const m = decodeHrm(view([0x16, 72, 0x33, 0x03, 0x3e, 0x03]));
  assert.equal(m.hrBpm, 72);
  assert.equal(m.contactSupported, true);
  assert.equal(m.contactDetected, true);
  assert.deepEqual(m.rrMs, [(819 * 1000) / 1024, (830 * 1000) / 1024]);

  const idle = decodeHrm(view([0x04, 0]));
  assert.equal(idle.hrBpm, 0);
  assert.equal(idle.contactSupported, true);
  assert.equal(idle.contactDetected, false);
  assert.deepEqual(idle.rrMs, []);

  assert.equal(decodeHrm(view([0x07, 0x2c, 0x01])).hrBpm, 300);
});

test('PLX continuous', () => {
  const p = decodePlxContinuous(view([0x00, 0xcf, 0xf3, 0xbc, 0xf2]));
  assert.equal(p.spo2Pct, 97.5);
  assert.equal(p.prBpm, 70);

  const noSpo2 = decodePlxContinuous(view([0x00, 0xff, 0x07, 0xbc, 0xf2]));
  assert.ok(Number.isNaN(noSpo2.spo2Pct));
  assert.equal(noSpo2.prBpm, 70);
});

test('beat event', () => {
  const b = decodeBeat(view([...le32(0x11223344), ...le32(800000), ...le32(160000), ...le32(250000), 0x3f]));
  assert.deepEqual(b, {
    rPeakUs: 0x11223344,
    rrUs: 800000,
    patFootUs: 160000,
    patPeakUs: 250000,
    flags: 0x3f,
  });
  assert.ok(b.flags & FLAG.PAT_VALID);
  assert.throws(() => decodeBeat(view([1, 2, 3])), RangeError);
});

test('status', () => {
  const s = decodeStatus(view([0x03, ...le32(1), ...le32(2), ...le32(3), ...le32(4), ...le16(0x0506)]));
  assert.deepEqual(s, {
    flags: 0x03,
    ecgFifoOverflows: 1,
    ppgFifoOverflows: 2,
    rbOverflows: 3,
    gaps: 4,
    i2cErrors: 0x0506,
  });
});

test('raw records, including negative ECG', () => {
  const bytes = [2, ...le32(1000), ...le32(-5), ...le32(100), ...le32(200), ...le32(4906), ...le32(7), ...le32(101), ...le32(201)];
  assert.deepEqual(decodeRaw(view(bytes)), [
    { tUs: 1000, ecg: -5, red: 100, ir: 200 },
    { tUs: 4906, ecg: 7, red: 101, ir: 201 },
  ]);
  // A count larger than the payload only yields the complete records.
  assert.equal(decodeRaw(view([5, ...bytes.slice(1, 17)])).length, 1);
});

test('timestamp unwrapping across the 32-bit wrap', () => {
  const u = new TimestampUnwrapper();
  assert.equal(u.unwrap(0xfffff000), 0xfffff000);
  assert.equal(u.unwrap(0x00000100), 0x100000100);
  // An older event (beats arrive about one beat late) maps before the newest.
  assert.equal(u.unwrap(0xffffff00), 0xffffff00);
  assert.equal(u.unwrap(0x00000200), 0x100000200);
});

test('baseline remover settles to zero on a constant input', () => {
  const f = new BaselineRemover(0.5, 256);
  assert.equal(f.process(150000), 0); // primed by the first sample
  for (let i = 0; i < 100; i++) assert.equal(f.process(150000), 0);
});

test('PPG display filter inverts pulses and re-primes after a gap', () => {
  const f = new GapAwareFilter(new PpgDisplayFilter(256));
  f.process(0, 100000);
  // A dip in the raw value (more blood) shows as a rise on screen.
  let y = 0;
  for (let i = 1; i <= 20; i++) y = f.process(i * 3906, 99000);
  assert.ok(y > 0);
  // After a 2 s gap the filter starts over, so there is no transient.
  assert.equal(f.process(2_000_000 + 20 * 3906, 50000), 0);
});

test('playhead advances with wall clock but never passes the data', () => {
  const p = new Playhead();
  assert.equal(p.update(null, 0), null);
  assert.equal(p.update(1_000_000, 0), 1_000_000);
  assert.equal(p.update(1_000_000, 50), 1_000_000); // clamped to newest sample
  assert.equal(p.update(1_100_000, 80), 1_030_000); // +30 ms of wall clock
  assert.equal(p.update(2_000_000, 90), 1_900_000); // fell too far behind: snaps
});
