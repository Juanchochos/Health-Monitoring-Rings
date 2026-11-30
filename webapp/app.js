import { CardioRingConnection, bluetoothAvailable } from './ble.js';
import {
  FLAG,
  TimestampUnwrapper,
  decodeBeat,
  decodeHrm,
  decodePlxContinuous,
  decodeRaw,
  decodeStatus,
} from './decode.js';
import { EcgDisplayFilter, GapAwareFilter, PpgDisplayFilter } from './filters.js';
import { Playhead, StripChart } from './plot.js';

const RECORD_RATE_HZ = 256; // ECG_SAMPLE_RATE_HZ: one raw record per ECG sample
const PAT_MEDIAN_BEATS = 8; // PAT_HISTORY in lib/dsp/pat.h
const STALE_MS = 7000; // a value not refreshed for this long shows as "--"
const RAW_IDLE_MS = 3000;
const TEXT_REFRESH_MS = 250;

const $ = (id) => document.getElementById(id);

const charts = {
  ecg: new StripChart($('ecg-canvas'), { traceVar: '--trace-ecg' }),
  ir: new StripChart($('ir-canvas'), { traceVar: '--trace-ir' }),
  red: new StripChart($('red-canvas'), { traceVar: '--trace-red' }),
};
const filters = {
  ecg: new GapAwareFilter(new EcgDisplayFilter(RECORD_RATE_HZ)),
  ir: new GapAwareFilter(new PpgDisplayFilter(RECORD_RATE_HZ)),
  red: new GapAwareFilter(new PpgDisplayFilter(RECORD_RATE_HZ)),
};
const unwrapper = new TimestampUnwrapper();
const playhead = new Playhead();

// Each reading is { value, at } where `at` is performance.now() on arrival.
let state;
function resetState() {
  state = {
    hr: null,
    rr: null,
    pr: null,
    spo2: null,
    contact: null,
    finger: null,
    patFoot: [],
    patPeak: [],
    patAt: 0,
    status: null,
    latestRawUs: null,
    lastRawMs: null,
    rawRecords: 0,
    rawRate: 0,
  };
}
resetState();

const reading = (value) => ({ value, at: performance.now() });
const fresh = (r) => r !== null && r.value !== null && performance.now() - r.at < STALE_MS;

function median(values) {
  if (values.length === 0) return null;
  const s = [...values].sort((a, b) => a - b);
  const mid = s.length >> 1;
  return s.length % 2 ? s[mid] : (s[mid - 1] + s[mid]) / 2;
}

function pushLimited(list, value) {
  list.push(value);
  if (list.length > PAT_MEDIAN_BEATS) list.shift();
}

// ---- Characteristic handlers ------------------------------------------------

const handlers = {
  hrm(dv) {
    const m = decodeHrm(dv);
    // The firmware's 2 s keepalive sends HR = 0 while heart rate is not valid.
    state.hr = reading(m.hrBpm > 0 ? m.hrBpm : null);
    if (m.rrMs.length > 0) state.rr = reading(m.rrMs[m.rrMs.length - 1]);
    if (m.contactSupported) state.contact = reading(m.contactDetected);
  },

  plx(dv) {
    const p = decodePlxContinuous(dv);
    state.spo2 = reading(Number.isNaN(p.spo2Pct) ? null : p.spo2Pct);
    state.pr = reading(Number.isNaN(p.prBpm) ? null : p.prBpm);
  },

  beat(dv) {
    const b = decodeBeat(dv);
    const t = unwrapper.unwrap(b.rPeakUs);
    for (const chart of Object.values(charts)) chart.addMarker(t);
    state.contact = reading((b.flags & FLAG.ECG_CONTACT) !== 0);
    state.finger = reading((b.flags & FLAG.PPG_FINGER) !== 0);
    if (b.rrUs > 0) state.rr = reading(b.rrUs / 1000);
    if (b.flags & FLAG.PAT_VALID) {
      pushLimited(state.patFoot, b.patFootUs / 1000);
      pushLimited(state.patPeak, b.patPeakUs / 1000);
      state.patAt = performance.now();
    }
  },

  status(dv) {
    const s = decodeStatus(dv);
    state.status = s;
    state.contact = reading((s.flags & FLAG.ECG_CONTACT) !== 0);
    state.finger = reading((s.flags & FLAG.PPG_FINGER) !== 0);
    if (!(s.flags & FLAG.PPG_FINGER)) {
      state.patFoot = [];
      state.patPeak = [];
    }
  },

  raw(dv) {
    for (const r of decodeRaw(dv)) {
      const t = unwrapper.unwrap(r.tUs);
      charts.ecg.push(t, filters.ecg.process(t, r.ecg));
      charts.ir.push(t, filters.ir.process(t, r.ir));
      charts.red.push(t, filters.red.process(t, r.red));
      if (state.latestRawUs === null || t > state.latestRawUs) state.latestRawUs = t;
      state.rawRecords++;
    }
    state.lastRawMs = performance.now();
  },
};

// ---- Connection ---------------------------------------------------------------

const button = $('connect');
let phase = 'idle'; // idle | connecting | connected | dropped

const connection = new CardioRingConnection(handlers, {
  onDisconnect: () => {
    // Only a live link dropping matters; a failed connect attempt (whose
    // event can arrive after run() has finished) is reported by run().
    if (phase !== 'connected') return;
    setPhase('dropped');
    log('Disconnected');
  },
  onLog: log,
});

function log(message) {
  $('log').textContent = message;
}

function setPhase(next) {
  phase = next;
  const labels = {
    idle: 'Connect',
    connecting: 'Connecting...',
    connected: 'Disconnect',
    dropped: 'Reconnect',
  };
  button.textContent = labels[next];
  button.disabled = next === 'connecting';
  const pill = $('link');
  pill.dataset.state = next;
  pill.textContent = { idle: 'Not connected', connecting: 'Connecting', connected: 'Connected', dropped: 'Disconnected' }[next];
}

// A new connection may follow a device reboot (clock restarts), so all
// time-based state starts over.
function resetStreams() {
  resetState();
  unwrapper.reset();
  playhead.reset();
  for (const f of Object.values(filters)) f.reset();
  for (const c of Object.values(charts)) c.clear();
}

async function run(action) {
  setPhase('connecting');
  try {
    resetStreams();
    await action();
    setPhase('connected');
  } catch (err) {
    // Includes closing the device picker ("User cancelled the requestDevice() chooser").
    connection.disconnect();
    setPhase(connection.device ? 'dropped' : 'idle');
    log(err.message);
  }
}

button.addEventListener('click', () => {
  if (phase === 'connected') {
    connection.disconnect();
  } else if (phase === 'dropped') {
    run(() => connection.connect());
  } else if (phase === 'idle') {
    run(() => connection.requestAndConnect());
  }
});

$('choose').addEventListener('click', () => {
  if (phase === 'connected') connection.disconnect();
  run(() => connection.requestAndConnect());
});

if (!bluetoothAvailable()) {
  $('unsupported').hidden = false;
  button.disabled = true;
  $('choose').disabled = true;
}

// ---- Rendering --------------------------------------------------------------

function show(id, r, digits) {
  $(id).textContent = fresh(r) ? r.value.toFixed(digits) : '--';
}

function showFlag(id, r, onText, offText) {
  const node = $(id);
  if (!fresh(r)) {
    node.textContent = '--';
    node.dataset.on = '';
  } else {
    node.textContent = r.value ? onText : offText;
    node.dataset.on = r.value ? 'yes' : 'no';
  }
}

function renderText() {
  show('hr', state.hr, 0);
  show('rr', state.rr, 0);
  show('pr', state.pr, 0);
  show('spo2', state.spo2, 1);

  const patFresh = performance.now() - state.patAt < STALE_MS * 2;
  const foot = patFresh ? median(state.patFoot) : null;
  const peak = patFresh ? median(state.patPeak) : null;
  $('pat-foot').textContent = foot === null ? '--' : foot.toFixed(0);
  $('pat-peak').textContent = peak === null ? '--' : peak.toFixed(0);
  $('pat-n').textContent = patFresh && state.patFoot.length ? `median of ${state.patFoot.length}` : 'median of recent beats';

  showFlag('contact', state.contact, 'On', 'Off');
  showFlag('finger', state.finger, 'Present', 'Absent');

  const s = state.status;
  $('diag').textContent = s
    ? `ECG FIFO ovf ${s.ecgFifoOverflows} · PPG FIFO ovf ${s.ppgFifoOverflows} · ` +
      `ring ovf ${s.rbOverflows} · gaps ${s.gaps} · I2C err ${s.i2cErrors}`
    : '';
  $('rate').textContent = phase === 'connected' ? `${state.rawRate} records/s` : '';

  let hint = '';
  if (phase === 'connected') {
    if (!connection.hasRaw) {
      hint = 'This firmware has no raw characteristic. Rebuild with BLE_RAW_STREAM_ENABLE=1 for waveforms.';
    } else if (state.lastRawMs === null || performance.now() - state.lastRawMs > RAW_IDLE_MS) {
      hint =
        'No waveform data yet. The raw stream waits until the BLE packet size (MTU) is large enough; ' +
        'if this persists, disconnect and reconnect.';
    }
  }
  $('hint').textContent = hint;
  $('hint').hidden = hint === '';
}

setInterval(() => {
  state.rawRate = state.rawRecords;
  state.rawRecords = 0;
}, 1000);

function frame(nowMs) {
  const nowUs = playhead.update(state.latestRawUs, nowMs);
  for (const c of Object.values(charts)) c.draw(nowUs);
  requestAnimationFrame(frame);
}

setPhase('idle');
setInterval(renderText, TEXT_REFRESH_MS);
requestAnimationFrame(frame);
