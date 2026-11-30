// Bluetooth link statistics: packet loss from sequence numbers, ping
// round-trip time, and device-to-browser clock alignment for data age.
// Pure logic (no browser APIs) so it is unit-tested in decode.test.mjs.

// Counts packets lost between the firmware's notify() call and this page.
// The firmware numbers each notification it actually sends (u16, wrapping),
// so a gap in the sequence is a packet dropped in a Bluetooth stack (ESP32 or
// host) or the OS/browser. Drops in the firmware's own queues happen before
// numbering and are not counted. BLE retransmits at the radio level, so
// over-the-air errors show up as ping spikes, not here.
export class SeqTracker {
  constructor() {
    this.reset();
  }

  reset() {
    this.received = 0;
    this.lost = 0;
    this.expected = null;
  }

  // Forget the expected next number but keep the totals. Called on every new
  // connection, since the device may have rebooted in between.
  rebaseline() {
    this.expected = null;
  }

  add(seq) {
    this.received++;
    if (this.expected === null) {
      this.expected = (seq + 1) & 0xffff;
      return;
    }
    const gap = (seq - this.expected) & 0xffff;
    if (gap < 0x8000) {
      this.lost += gap;
      this.expected = (seq + 1) & 0xffff;
    }
    // Otherwise the packet is older than expected (a duplicate; BLE keeps
    // notifications in order), so neither the loss count nor `expected` moves.
  }

  get total() {
    return this.received + this.lost;
  }

  get lossPct() {
    return this.total ? (100 * this.lost) / this.total : 0;
  }
}

// Pings sent, echoed and lost, and round-trip statistics over recent echoes.
export class PingTracker {
  constructor({ timeoutMs = 2000, window = 30 } = {}) {
    this.timeoutMs = timeoutMs;
    this.window = window;
    this.reset();
  }

  reset() {
    this.sent = 0;
    this.received = 0;
    this.lost = 0;
    this.pending = new Map(); // token -> sent time (ms)
    this.rtts = [];
  }

  send(token, nowMs) {
    this.pending.set(token, nowMs);
    this.sent++;
  }

  // The write itself failed in the browser, so the ping never reached the
  // Bluetooth link: forget it instead of counting it as lost.
  cancel(token) {
    if (this.pending.delete(token)) {
      this.sent--;
    }
  }

  // Returns { rttMs, sentMs } for a pending token, or null for an unknown or
  // already-expired one (a late echo stays counted as lost).
  echo(token, nowMs) {
    const sentMs = this.pending.get(token);
    if (sentMs === undefined) {
      return null;
    }
    this.pending.delete(token);
    this.received++;
    const rttMs = nowMs - sentMs;
    this.rtts.push(rttMs);
    if (this.rtts.length > this.window) {
      this.rtts.shift();
    }
    return { rttMs, sentMs };
  }

  // Counts pings unanswered for longer than the timeout as lost.
  expire(nowMs) {
    for (const [token, sentMs] of this.pending) {
      if (nowMs - sentMs > this.timeoutMs) {
        this.pending.delete(token);
        this.lost++;
      }
    }
  }

  // On disconnect: pending pings are lost if the link dropped, but not when
  // the user disconnected on purpose.
  // Keeps sent == received + lost + pending.size.
  abandonPending(countAsLost) {
    if (countAsLost) {
      this.lost += this.pending.size;
    } else {
      this.sent -= this.pending.size;
    }
    this.pending.clear();
  }

  get total() {
    return this.received + this.lost;
  }

  get lossPct() {
    return this.total ? (100 * this.lost) / this.total : 0;
  }

  stats() {
    const n = this.rtts.length;
    if (n === 0) {
      return null;
    }
    let min = Infinity;
    let max = -Infinity;
    let sum = 0;
    for (const r of this.rtts) {
      min = Math.min(min, r);
      max = Math.max(max, r);
      sum += r;
    }
    return { last: this.rtts[n - 1], min, avg: sum / n, max, count: n };
  }
}

// Maps device time (µs, unwrapped) to this page's performance.now() clock.
// Each ping gives one estimate, NTP-style: the device read its clock roughly
// halfway through the round trip. The estimate from the fastest recent ping
// is the tightest, with an error of at most half its round-trip time.
export class ClockSync {
  constructor(window = 30) {
    this.window = window;
    this.reset();
  }

  reset() {
    this.samples = [];
  }

  add(sentMs, recvMs, deviceUs) {
    this.samples.push({ rttMs: recvMs - sentMs, offsetUs: deviceUs - ((sentMs + recvMs) / 2) * 1000 });
    if (this.samples.length > this.window) {
      this.samples.shift();
    }
  }

  best() {
    let best = null;
    for (const s of this.samples) {
      if (best === null || s.rttMs < best.rttMs) best = s;
    }
    return best;
  }

  get ready() {
    return this.samples.length > 0;
  }

  // Half the best round trip: the worst-case error of deviceToLocalMs().
  get uncertaintyMs() {
    const b = this.best();
    return b ? b.rttMs / 2 : null;
  }

  deviceToLocalMs(deviceUs) {
    const b = this.best();
    return b ? (deviceUs - b.offsetUs) / 1000 : null;
  }
}

// Median of the most recent values (a fixed count).
export class RecentMedian {
  constructor(size = 40) {
    this.size = size;
    this.values = [];
  }

  reset() {
    this.values = [];
  }

  add(v) {
    this.values.push(v);
    if (this.values.length > this.size) {
      this.values.shift();
    }
  }

  get value() {
    if (this.values.length === 0) return null;
    const s = [...this.values].sort((a, b) => a - b);
    const mid = s.length >> 1;
    return s.length % 2 ? s[mid] : (s[mid - 1] + s[mid]) / 2;
  }
}
