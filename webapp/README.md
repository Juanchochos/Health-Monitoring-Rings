# CardioRing web monitor

A local web page that connects to the ring over Bluetooth Low Energy and shows
the live values and the ECG, PPG infrared and PPG red waveforms. Plain
HTML/JS: no npm, no build step.

## Run

```bash
cd webapp
python3 -m http.server 8000
```

Open <http://localhost:8000> in **Chrome or Edge** and click **Connect**, then
pick `CardioRing`.

- Web Bluetooth only exists in Chromium browsers (not Safari or Firefox), and
  only on `localhost` or HTTPS. Opening `index.html` as a file does not work.
- macOS asks once to let the browser use Bluetooth (System Settings → Privacy
  & Security → Bluetooth).
- On Linux, Chrome may need `chrome://flags/#enable-experimental-web-platform-features`.
- Only one central can be connected at a time: disconnect nRF Connect or any
  phone app first.
- Waveforms need firmware built with `BLE_RAW_STREAM_ENABLE=1` (the default).

## What is shown and where it comes from

| Display | Source characteristic | Notes |
| --- | --- | --- |
| Heart rate, RR | Heart Rate Measurement 0x2A37 | `--` while HR is not valid (the firmware sends 0) |
| Pulse rate, SpO2 | PLX Continuous 0x2A5F (1 Hz) | SpO2 uses the uncalibrated Maxim curve |
| PAT to foot / peak | Custom beat `…0002` | Median of the last 8 beats flagged PAT-valid. Firmware subtracts the MAX30003 ECG pipeline delay (113.61 ms); the PPG delay (about 0.4 ms) is not corrected. Treat PAT as a trend, not an absolute reference |
| Electrodes | 0x2A37 contact bit, beat and status flags | Updates at least every 2 s |
| Finger | Beat and status flags | Can lag up to 5 s (status is sent every 5 s) |
| Counters in the footer | Custom status `…0003` (every 5 s) | FIFO / ring buffer overflows, gaps, I2C errors |
| ECG, PPG IR, PPG red | Custom raw `…0004` | 256 records/s, one per ECG sample with the latest PPG sample held |

Any value not refreshed for 7 s shows `--`. Dashed vertical lines on the
waveforms are R-peaks reported by the firmware; they appear about one beat late
because the firmware waits for the matching PPG pulse before sending a beat.

Waveforms are filtered for display only (`filters.js`): ECG baseline wander is
removed (the MAX30003 already band-limits on chip); PPG is inverted so pulses
point up, its DC level is removed, and it is lightly smoothed. Each graph scales
its own y-axis. None of this affects the values in the tiles, which all come
from the firmware's DSP.

If the waveform hint "No waveform data yet" stays up, the BLE packet size
(MTU) was not raised: the firmware only streams raw data once it can fit at
least 4 records per notification. Disconnect and reconnect.

## Files

| File | Contents |
| --- | --- |
| `index.html` | Page layout and styles (light and dark) |
| `app.js` | Wires characteristics to state, charts and the value tiles |
| `ble.js` | Device picker, connect/reconnect, notifications |
| `decode.js` | Byte decoders mirroring `lib/protocol/ble_payload.c`, 32-bit timestamp unwrapping |
| `filters.js` | Display-only filters |
| `plot.js` | Scrolling canvas strip charts |
| `decode.test.mjs` | Unit tests (decoders use the same byte vectors as `test/test_ble_payload`) |

## Tests

```bash
cd webapp
node --test
```
