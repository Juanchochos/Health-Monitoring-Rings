// Scrolling strip charts on <canvas>. Time is the device clock in
// microseconds (already unwrapped), so beat markers line up with samples.

const CAPACITY = 4096; // samples kept per chart (16 s at 256 Hz)
// The trace is broken where consecutive samples are further apart than this,
// so a lost packet (15 samples, ~58 ms) shows as a gap instead of a straight
// line drawn across it. Records arrive every 3.9 ms (256 Hz).
const GAP_US = 12000;

export class StripChart {
  constructor(canvas, { windowS = 5, traceVar = '--trace', emptyText = 'Waiting for data' } = {}) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d');
    this.windowUs = windowS * 1e6;
    this.traceVar = traceVar;
    this.emptyText = emptyText;
    this.t = new Float64Array(CAPACITY);
    this.y = new Float32Array(CAPACITY);
    this.head = 0;
    this.count = 0;
    this.markers = [];
    this.lo = null;
    this.hi = null;
  }

  clear() {
    this.head = 0;
    this.count = 0;
    this.markers = [];
    this.lo = null;
    this.hi = null;
  }

  push(tUs, value) {
    this.t[this.head] = tUs;
    this.y[this.head] = value;
    this.head = (this.head + 1) % CAPACITY;
    if (this.count < CAPACITY) {
      this.count++;
    }
  }

  addMarker(tUs) {
    this.markers.push(tUs);
    if (this.markers.length > 64) {
      this.markers.shift();
    }
  }

  // Grows the y range at once to fit new extremes, shrinks it slowly so the
  // trace does not jump around from beat to beat.
  updateScale(min, max) {
    const pad = Math.max((max - min) * 0.1, 1);
    const lo = min - pad;
    const hi = max + pad;
    if (this.lo === null) {
      this.lo = lo;
      this.hi = hi;
      return;
    }
    this.lo = lo < this.lo ? lo : this.lo + (lo - this.lo) * 0.05;
    this.hi = hi > this.hi ? hi : this.hi + (hi - this.hi) * 0.05;
  }

  resize() {
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(this.canvas.clientWidth * dpr));
    const h = Math.max(1, Math.round(this.canvas.clientHeight * dpr));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    return dpr;
  }

  draw(nowUs) {
    const dpr = this.resize();
    const { ctx, canvas } = this;
    const w = canvas.width;
    const h = canvas.height;
    const css = getComputedStyle(canvas);
    const color = (name) => css.getPropertyValue(name).trim();
    ctx.clearRect(0, 0, w, h);

    const drawEmpty = () => {
      this.lo = null;
      this.hi = null;
      ctx.fillStyle = color('--muted');
      ctx.font = `${13 * dpr}px system-ui, sans-serif`;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(this.emptyText, w / 2, h / 2);
    };
    if (nowUs === null) {
      drawEmpty();
      return;
    }

    const start = nowUs - this.windowUs;
    const xOf = (tUs) => ((tUs - start) / this.windowUs) * w;

    // One faint vertical line per second of device time.
    ctx.strokeStyle = color('--grid');
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let s = Math.ceil(start / 1e6); s * 1e6 <= nowUs; s++) {
      const x = Math.round(xOf(s * 1e6)) + 0.5;
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
    }
    ctx.stroke();

    const oldest = (this.head - this.count + CAPACITY) % CAPACITY;
    let min = Infinity;
    let max = -Infinity;
    let first = -1;
    for (let k = 0; k < this.count; k++) {
      const i = (oldest + k) % CAPACITY;
      const t = this.t[i];
      if (t < start || t > nowUs) continue;
      if (first < 0) first = k;
      const v = this.y[i];
      if (v < min) min = v;
      if (v > max) max = v;
    }

    if (first < 0) {
      drawEmpty();
      return;
    }

    this.updateScale(min, max);
    const span = this.hi - this.lo;
    const yOf = (v) => h - ((v - this.lo) / span) * h;

    // R-peak markers.
    ctx.strokeStyle = color('--marker');
    ctx.setLineDash([4 * dpr, 4 * dpr]);
    ctx.beginPath();
    for (const m of this.markers) {
      if (m < start || m > nowUs) continue;
      const x = Math.round(xOf(m)) + 0.5;
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
    }
    ctx.stroke();
    ctx.setLineDash([]);

    // Trace.
    ctx.strokeStyle = color(this.traceVar);
    ctx.lineWidth = 1.5 * dpr;
    ctx.lineJoin = 'round';
    ctx.beginPath();
    let prevT = null;
    for (let k = first; k < this.count; k++) {
      const i = (oldest + k) % CAPACITY;
      const t = this.t[i];
      if (t > nowUs) break;
      const x = xOf(t);
      const y = yOf(this.y[i]);
      if (prevT !== null && t - prevT <= GAP_US) {
        ctx.lineTo(x, y);
      } else {
        ctx.moveTo(x, y);
      }
      prevT = t;
    }
    ctx.stroke();
  }
}

// Turns bursty packet arrival (one packet every ~50 ms) into smooth scrolling:
// the playhead advances with wall-clock time but never passes the newest
// sample, and snaps forward if it falls too far behind.
export class Playhead {
  constructor() {
    this.reset();
  }

  reset() {
    this.tUs = null;
    this.lastMs = null;
  }

  update(latestUs, nowMs) {
    if (latestUs === null) {
      return null;
    }
    if (this.tUs === null) {
      this.tUs = latestUs;
    } else {
      this.tUs += (nowMs - this.lastMs) * 1000;
    }
    this.lastMs = nowMs;
    if (this.tUs > latestUs) {
      this.tUs = latestUs;
    } else if (latestUs - this.tUs > 300000) {
      this.tUs = latestUs - 100000;
    }
    return this.tUs;
  }
}
