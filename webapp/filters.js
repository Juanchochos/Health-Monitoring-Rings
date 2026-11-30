// Display-only filters. They make the raw stream readable on screen and are
// not used for any value shown in the tiles (those come from the firmware).

const MAX_GAP_US = 500000; // re-prime after a stream gap longer than this

// One-pole low-pass whose state starts at the first input, so a large sensor
// offset does not produce a long start-up transient.
export class OnePoleLowPass {
  constructor(cutoffHz, sampleRateHz) {
    this.alpha = 1 - Math.exp((-2 * Math.PI * cutoffHz) / sampleRateHz);
    this.y = null;
  }

  reset() {
    this.y = null;
  }

  process(x) {
    this.y = this.y === null ? x : this.y + this.alpha * (x - this.y);
    return this.y;
  }
}

// Subtracts a slow moving baseline (DC offset and drift).
export class BaselineRemover {
  constructor(cutoffHz, sampleRateHz) {
    this.baseline = new OnePoleLowPass(cutoffHz, sampleRateHz);
  }

  reset() {
    this.baseline.reset();
  }

  process(x) {
    return x - this.baseline.process(x);
  }
}

// ECG: the MAX30003 already band-limits to 0.5-40 Hz on chip, so only the
// remaining baseline wander is removed.
export class EcgDisplayFilter {
  constructor(sampleRateHz) {
    this.baseline = new BaselineRemover(0.5, sampleRateHz);
  }

  reset() {
    this.baseline.reset();
  }

  process(x) {
    return this.baseline.process(x);
  }
}

// PPG: the raw value falls as blood volume rises, so it is negated to make
// pulses point up. The ~100k-count DC level is removed with the same 0.3 Hz
// corner the firmware uses, then two 6 Hz poles smooth the steps left by the
// 100 Hz PPG samples being held at the 256 Hz ECG record rate.
export class PpgDisplayFilter {
  constructor(sampleRateHz) {
    this.baseline = new BaselineRemover(0.3, sampleRateHz);
    this.smooth1 = new OnePoleLowPass(6, sampleRateHz);
    this.smooth2 = new OnePoleLowPass(6, sampleRateHz);
  }

  reset() {
    this.baseline.reset();
    this.smooth1.reset();
    this.smooth2.reset();
  }

  process(x) {
    return this.smooth2.process(this.smooth1.process(this.baseline.process(-x)));
  }
}

// Runs one filter over a timestamped stream and re-primes it after a gap, so
// a reconnect or dropped packets do not show a filter transient.
export class GapAwareFilter {
  constructor(filter) {
    this.filter = filter;
    this.lastUs = null;
  }

  reset() {
    this.filter.reset();
    this.lastUs = null;
  }

  process(tUs, x) {
    if (this.lastUs !== null && (tUs - this.lastUs > MAX_GAP_US || tUs < this.lastUs)) {
      this.filter.reset();
    }
    this.lastUs = tUs;
    return this.filter.process(x);
  }
}
