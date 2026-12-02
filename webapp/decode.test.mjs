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
  decodePing,
  encodePingRequest,
} from './decode.js';
import { BaselineRemover, GapAwareFilter, PpgDisplayFilter } from './filters.js';
import { ClockSync, PingTracker, RecentMedian, SeqTracker } from './link.js';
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

test('beat event (same bytes as the C encoder test)', () => {
  const bytes = [0xb2, 0xa1, 0x44, 0x33, 0x22, 0x11, 0x00, 0x35, 0x0c, 0x00,
    0x00, 0x71, 0x02, 0x00, 0x90, 0xd0, 0x03, 0x00, 0x3f];
  const b = decodeBeat(view(bytes));
  assert.deepEqual(b, {
    seq: 0xa1b2,
    rPeakUs: 0x11223344,
    rrUs: 800000,
    patFootUs: 160000,
    patPeakUs: 250000,
    flags: 0x3f,
  });
  assert.ok(b.flags & FLAG.PAT_VALID);
  // A 17-byte beat from older firmware is rejected with a clear message.
  assert.throws(() => decodeBeat(view(bytes.slice(0, 17))), /firmware older/);
});

test('status (same bytes as the C encoder test)', () => {
  const bytes = [0x02, 0x01, 0x43, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 0x06, 0x05, 0xe7, 0x00];
  const s = decodeStatus(view(bytes));
  assert.deepEqual(s, {
    seq: 0x0102,
    flags: 0x43,
    ecgFifoOverflows: 1,
    ppgFifoOverflows: 2,
    rbOverflows: 3,
    gaps: 4,
    i2cErrors: 0x0506,
    piPct: 2.31,
  });
  assert.ok(s.flags & FLAG.PI_VALID);
});

test('status: perfusion index is null unless the flag is set', () => {
  const bytes = [0x02, 0x01, 0x03, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 0x06, 0x05, 0xe7, 0x00];
  assert.equal(decodeStatus(view(bytes)).piPct, null);
});

test('status: 21-byte packet from older firmware still decodes, piPct null', () => {
  const old = [0x02, 0x01, 0x43, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 0x06, 0x05];
  const s = decodeStatus(view(old));
  assert.equal(s.seq, 0x0102);
  assert.equal(s.i2cErrors, 0x0506);
  assert.equal(s.piPct, null);
  assert.throws(() => decodeStatus(view(old.slice(0, 20))), /firmware older/);
});

test('status: perfusion index extremes', () => {
  const head = [0x00, 0x00, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
  assert.equal(decodeStatus(view([...head, 0xff, 0xff])).piPct, 655.35);
  assert.equal(decodeStatus(view([...head, 0x00, 0x00])).piPct, 0);
});

test('raw records, including negative ECG', () => {
  const records = [...le32(1000), ...le32(-5), ...le32(100), ...le32(200), ...le32(4906), ...le32(7), ...le32(101), ...le32(201)];
  assert.deepEqual(decodeRaw(view([0xff, 0xff, 2, ...records])), {
    seq: 0xffff,
    records: [
      { tUs: 1000, ecg: -5, red: 100, ir: 200 },
      { tUs: 4906, ecg: 7, red: 101, ir: 201 },
    ],
  });
  // A count larger than the payload only yields the complete records.
  assert.equal(decodeRaw(view([0, 0, 5, ...records.slice(0, 16)])).records.length, 1);
});

test('ping request and echo (same bytes as the C encoder test)', () => {
  assert.deepEqual([...encodePingRequest(0x12345678)], [0x78, 0x56, 0x34, 0x12]);
  assert.deepEqual(decodePing(view([0x78, 0x56, 0x34, 0x12, 0xbe, 0xba, 0xfe, 0xca])), {
    token: 0x12345678,
    deviceUs: 0xcafebabe,
  });
});

test('sequence tracker counts gaps, wraps at 65535 and ignores duplicates', () => {
  const t = new SeqTracker();
  for (const seq of [10, 11, 12]) t.add(seq);
  assert.deepEqual([t.received, t.lost], [3, 0]);
  t.add(15); // 13 and 14 never arrived
  assert.deepEqual([t.received, t.lost], [4, 2]);
  assert.equal(t.lossPct, (100 * 2) / 6);
  t.add(15); // duplicate: received but neither lost nor moving forward
  assert.equal(t.lost, 2);
  t.add(16);
  assert.equal(t.lost, 2);

  const w = new SeqTracker();
  for (const seq of [65534, 65535, 0, 1]) w.add(seq);
  assert.equal(w.lost, 0);
  w.add(4); // 2 and 3 lost just after the wrap
  assert.equal(w.lost, 2);

  // A new connection starts from whatever number the device sends next.
  w.rebaseline();
  w.add(500);
  assert.deepEqual([w.received, w.lost], [6, 2]);
});

test('ping tracker: round trips, timeouts, cancel and disconnects', () => {
  const p = new PingTracker({ timeoutMs: 2000, window: 3 });
  p.send(1, 0);
  assert.deepEqual(p.echo(1, 40), { rttMs: 40, sentMs: 0 });
  assert.equal(p.echo(1, 50), null); // already answered

  p.send(2, 1000);
  p.expire(2500);
  assert.equal(p.lost, 0); // 1.5 s: still waiting
  p.expire(3001);
  assert.equal(p.lost, 1);
  assert.equal(p.echo(2, 3100), null); // late echo stays lost

  p.send(3, 4000);
  p.cancel(3); // the browser write failed: not a Bluetooth loss
  assert.deepEqual([p.sent, p.received, p.lost], [2, 1, 1]);

  for (const [token, rtt] of [[4, 30], [5, 60], [6, 90]]) {
    p.send(token, 5000);
    p.echo(token, 5000 + rtt);
  }
  assert.deepEqual(p.stats(), { last: 90, min: 30, avg: 60, max: 90, count: 3 }); // window of 3

  p.send(7, 6000);
  p.abandonPending(true); // link dropped
  p.send(8, 7000);
  p.abandonPending(false); // user disconnected
  assert.deepEqual([p.sent, p.received, p.lost], [6, 4, 2]);
  assert.equal(p.lossPct, (100 * 2) / 6);
});

test('clock sync maps device time to page time from the fastest ping', () => {
  const c = new ClockSync();
  assert.equal(c.deviceToLocalMs(0), null);
  // Device clock = page clock + 5 s. A symmetric 20 ms round trip, then a slow
  // and lopsided 200 ms one that must not be used.
  const offsetUs = 5_000_000;
  c.add(1000, 1020, offsetUs + 1010 * 1000);
  c.add(2000, 2200, offsetUs + 2190 * 1000);
  assert.equal(c.uncertaintyMs, 10);
  assert.equal(c.deviceToLocalMs(offsetUs + 3000 * 1000), 3000);
});

test('recent median', () => {
  const m = new RecentMedian(3);
  assert.equal(m.value, null);
  for (const v of [100, 5, 7, 6]) m.add(v); // 100 has dropped out
  assert.equal(m.value, 6);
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
