import { CardioRingConnection, bluetoothAvailable } from './ble.js';
import {
  FLAG,
  TimestampUnwrapper,
  decodeBeat,
  decodeHrm,
  decodePing,
  decodePlxContinuous,
  decodeRaw,
  decodeStatus,
} from './decode.js';
import { EcgDisplayFilter, GapAwareFilter, PpgDisplayFilter } from './filters.js';
import { ClockSync, PingTracker, RecentMedian, SeqTracker } from './link.js';
import { Playhead, StripChart } from './plot.js';

const RECORD_RATE_HZ = 256; // ECG_SAMPLE_RATE_HZ: one raw record per ECG sample
const PAT_MEDIAN_BEATS = 8; // PAT_HISTORY in lib/dsp/pat.h
const STALE_MS = 7000; // a value not refreshed for this long shows as "--"
const RAW_IDLE_MS = 3000;
const TEXT_REFRESH_MS = 250;
const PING_PERIOD_MS = 1000;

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
    pi: null,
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

// Bluetooth link statistics. Unlike `state` they survive reconnects, so the
// totals cover the whole session until "Reset counters" is pressed.
const link = {
  seq: { raw: new SeqTracker(), beat: new SeqTracker(), status: new SeqTracker() },
  ping: new PingTracker(),
  clock: new ClockSync(),
  age: new RecentMedian(40), // ~2 s of waveform packets
  disconnects: 0,
};
let nextToken = 1;
let pingBusy = false;
let userDisconnect = false;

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
    link.seq.beat.add(b.seq);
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

  status(dv, fromRead = false) {
    const s = decodeStatus(dv);
    if (!fromRead) link.seq.status.add(s.seq);
    state.status = s;
    // Perfusion index rides on the status packet (every 5 s); null when the
    // firmware has no valid value, which clears the tile.
    state.pi = s.piPct === null ? null : reading(s.piPct);
    state.contact = reading((s.flags & FLAG.ECG_CONTACT) !== 0);
    state.finger = reading((s.flags & FLAG.PPG_FINGER) !== 0);
    if (!(s.flags & FLAG.PPG_FINGER)) {
      state.patFoot = [];
      state.patPeak = [];
    }
  },

  raw(dv) {
    const now = performance.now();
    const { seq, records } = decodeRaw(dv);
    link.seq.raw.add(seq);
    let newest = null;
    for (const r of records) {
      const t = unwrapper.unwrap(r.tUs);
      charts.ecg.push(t, filters.ecg.process(t, r.ecg));
      charts.ir.push(t, filters.ir.process(t, r.ir));
      charts.red.push(t, filters.red.process(t, r.red));
      if (state.latestRawUs === null || t > state.latestRawUs) state.latestRawUs = t;
      if (newest === null || t > newest) newest = t;
      state.rawRecords++;
    }
    state.lastRawMs = now;
    // Data age: how long ago (on this page's clock) the newest sample in the
    // packet was taken by the sensor.
    if (newest !== null && link.clock.ready) {
      link.age.add(now - link.clock.deviceToLocalMs(newest));
    }
  },

  ping(dv) {
    const now = performance.now();
    const p = decodePing(dv);
    const echo = link.ping.echo(p.token, now);
    if (echo) link.clock.add(echo.sentMs, now, unwrapper.unwrap(p.deviceUs));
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
    const dropped = !userDisconnect;
    userDisconnect = false;
    link.ping.abandonPending(dropped);
    if (dropped) link.disconnects++;
    setPhase('dropped');
    log(dropped ? 'Connection lost' : 'Disconnected');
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
  for (const t of Object.values(link.seq)) t.rebaseline();
  link.ping.abandonPending(false);
  link.clock.reset();
  link.age.reset();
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
    userDisconnect = false;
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
    userDisconnect = true;
    connection.disconnect();
  } else if (phase === 'dropped') {
    run(() => connection.connect());
  } else if (phase === 'idle') {
    run(() => connection.requestAndConnect());
  }
});

$('choose').addEventListener('click', () => {
  if (phase === 'connected') {
    userDisconnect = true;
    connection.disconnect();
  }
  run(() => connection.requestAndConnect());
});

if (!bluetoothAvailable()) {
  $('unsupported').hidden = false;
  button.disabled = true;
  $('choose').disabled = true;
}

$('ln-reset').addEventListener('click', () => {
  for (const t of Object.values(link.seq)) t.reset();
  link.ping.reset();
  link.age.reset();
  link.disconnects = 0;
});

// One ping per second. A write that fails inside the browser never reached
// the link, so it is cancelled rather than counted as lost.
async function pingTick() {
  link.ping.expire(performance.now());
  if (phase !== 'connected' || !connection.hasPing || pingBusy) return;
  pingBusy = true;
  const token = nextToken;
  nextToken = (nextToken + 1) >>> 0 || 1;
  link.ping.send(token, performance.now());
  try {
    await connection.sendPing(token);
  } catch {
    link.ping.cancel(token);
  } finally {
    pingBusy = false;
  }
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
  show('pi', state.pi, 2);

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

  renderLink();
}

function fmtPct(lost, pct) {
  if (lost === 0) return '0 %';
  return pct < 0.01 ? '<0.01 %' : `${pct.toFixed(2)} %`;
}

const LOSS_ROWS = [
  ['Waveform', () => link.seq.raw],
  ['Beats', () => link.seq.beat],
  ['Status', () => link.seq.status],
  ['Ping echoes', () => link.ping],
];
const lossCells = LOSS_ROWS.map(([label]) => {
  const tr = document.createElement('tr');
  const cells = [label, '', '', ''].map((text) => {
    const td = document.createElement('td');
    td.textContent = text;
    tr.append(td);
    return td;
  });
  $('ln-rows').append(tr);
  return cells;
});

function renderLink() {
  const connected = phase === 'connected';
  const ps = link.ping.stats();
  $('ln-ping').textContent = ps ? ps.last.toFixed(0) : '--';
  $('ln-ping-sub').textContent = ps
    ? `min ${ps.min.toFixed(0)} · avg ${ps.avg.toFixed(0)} · max ${ps.max.toFixed(0)} ms (last ${ps.count})`
    : connected && !connection.hasPing
      ? 'not supported by this firmware'
      : 'waiting for an echo';

  const age = link.age.value;
  const unc = link.clock.uncertaintyMs;
  $('ln-age').textContent = age === null ? '--' : Math.max(0, age).toFixed(0);
  $('ln-age-sub').textContent =
    age === null ? 'needs ping and waveform data' : `±${unc.toFixed(0)} ms · sensor to this page, before drawing`;

  $('ln-disc').textContent = String(link.disconnects);

  let received = 0;
  let lost = 0;
  LOSS_ROWS.forEach(([, get], i) => {
    const t = get();
    received += t.received;
    lost += t.lost;
    lossCells[i][1].textContent = String(t.received);
    lossCells[i][2].textContent = String(t.lost);
    lossCells[i][3].textContent = fmtPct(t.lost, t.lossPct);
  });
  const total = received + lost;
  $('ln-total-rx').textContent = String(received);
  $('ln-total-lost').textContent = String(lost);
  $('ln-total-pct').textContent = fmtPct(lost, total ? (100 * lost) / total : 0);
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
setInterval(pingTick, PING_PERIOD_MS);
requestAnimationFrame(frame);
