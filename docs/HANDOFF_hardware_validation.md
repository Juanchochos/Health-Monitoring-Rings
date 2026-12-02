# Handoff: hardware validation results and pending changes (30 Nov 2026)

For teammates and their agents. Read this before merging so nothing here is overwritten.

## State of the repo when this was written

- Branch `democleanup`, same commit as `main` (`0803b91`, "Enhance DSP pipeline ... stale signal handling").
- The changes below are **uncommitted** in the working tree of Juan's checkout. They touch only the files listed here.

## Uncommitted changes (what, why, where)

| File | Change | Why |
| --- | --- | --- |
| `include/app_config.h` | `ECG_AFE_LATENCY_US` 0 -> **113610**; comments for `PPG_AFE_LATENCY_US` (kept 0) and SpO2 calibration | Removes the MAX30003 pipeline delay (256 sps, 40 Hz DLPF, DHPF on) so the ECG is timed at the moment the signal occurred. PAT grows by about 114 ms. |
| `lib/app/acq_task.cpp` | New `edge_pending()` helper; the "stuck line" retry loops now skip a line that has an unserviced edge | The retry was consuming new edges as polled reads (read-time timestamps). After the fix ECG `polled` stays flat and PPG `polled` is 0. |
| `lib/app/ppg_int_diag.cpp` | One format-string fix in a debug message | Compiler warning. |
| `webapp/index.html` | Tile subtitle "AFE latency not yet removed" -> "ECG filter delay removed" | Label was out of date. |
| `webapp/README.md` | PAT row of the table updated | Same. |
| `README.md` | Latency/SpO2 note, on-board-test note, edge-timestamp note updated | Same. |
| `docs/HANDOFF_hardware_validation.md` | This file | Merge guidance. |

**Merge guidance**
- Files most likely to conflict: `include/app_config.h`, `lib/app/acq_task.cpp`, `webapp/index.html`, `webapp/README.md`, `README.md`. Keep the values and logic above.
- Do **not** revert `ECG_AFE_LATENCY_US` to 0. If the ECG rate or `ECG_ONCHIP_DLPF_HZ` changes, recompute it from the datasheet (see comment in `app_config.h`).
- Do not remove the `edge_pending()` condition from the retry loops in `acq_task()`.
- The PAT numbers shown on the web page come entirely from firmware beat packets. The page does no latency math. Any firmware that predates the change shows PAT about 114 ms too short.
- UUIDs (`webapp/ble.js`) were not touched. `webapp/decode.js` changed only for the perfusion index (below) and still matches `lib/protocol/ble_payload.c`.

**Perfusion index (added later; protocol change, merge both sides together)**
- Firmware: new `lib/dsp/perfusion.c/.h` (median of the last 8 IR beats of 100 x AC/DC, valid after 3 beats and while a finger is present); `VITALS_FLAG_PI_VALID` (0x40) and `vitals_t.pi_pct`; `telemetry_status_t.pi_x100` (u16, 0.01 %); `phase4.cpp` fills it; the serial `V,` line has a new last column `pi_pct` (`tools/serial_logger.py` header updated).
- Protocol: the custom **status packet is now 23 bytes** (was 21): `... i2c_errors (u16), pi_x100 (u16)`. `ble_payload.c/.h` and `webapp/decode.js` must both carry this. The decoder still accepts 21-byte status packets from older firmware (PI shows `--`).
- Website: new "Perfusion index" tile (`index.html`, `app.js`). PI refreshes every 5 s because it rides on the status packet.
- Tests: `test/test_perfusion` (new), `test_pat` (pipeline PI checks), `test_ble_payload` (23-byte status), `webapp/decode.test.mjs` (same byte vectors).
- PI is a relative signal-quality measure. It differs a little from the AC/DC in `tools/validation_metrics.py` (different band and detrending).

## Hardware findings (real board: ESP32 NodeMCU-32S + MAX30003 + MAX30102)

- **MAX30102 INT pin.** On the first set of breakout boards INT was held at about 0 V and showed continuity to GND with the board unpowered. The cause was not identified (suspected module design or a defect; five boards behaved the same). It later worked. If PPG shows `lat=0/0us` in the Phase 3 stats, check INT with a multimeter before debugging code. The firmware falls back to timed reads, which keeps the PPG at about 100 Hz with no loss but without hardware timestamps.
- **Diagnostic.** `pio run -e esp32_ppgint_diag -t upload` prints the INT pin level, interrupt status registers and FIFO pointers every 200 ms.
- **MAX30102 loses its configuration when power is removed** and only the boot sequence configures it. Reset the board after any power glitch.
- **ECG quality.** Mains hum is large when the laptop is on its charger or the body touches other conductors. Battery power, moist fingertips on the electrodes, forearms resting on the table gave a clean ECG (60 Hz under 1 % of power). `contact=1` in the Phase 3 log shows the lead-off detector is happy.
- **Wiring in use:** ECG CS 5, INTB 26, SCK 18, MOSI 23, MISO 19; PPG SDA 21, SCL 22, INT 27. Test jumper GPIO 25 to 33 is only for the on-board IRQ test.

## Validation results

Phase 3 (interrupt acquisition), last run after the fix, 40 s, battery power:

| Check | Result |
| --- | --- |
| ECG sample spacing | 3906 us (exact 256 Hz) |
| ECG / PPG rate | 256 Hz / about 100 Hz |
| FIFO overflows, gaps, ring overflows, I2C errors | 0 |
| ECG / PPG `polled` | 1 / 0 (hardware timestamps on every batch) |
| PPG interrupt latency | about 12 us average, 0.27 ms max |
| ECG interrupt latency | about 0.1 ms average, 3.1 ms max |
| ECG vs PPG heart rate | 68.9 vs 69.4 bpm |

Phase 4 (full pipeline, serial output, 60 s):

| Output | Result |
| --- | --- |
| Valid after | about 10 s |
| ECG heart rate / PPG pulse rate | 71.2 / 70.9 bpm, mean difference 0.7 bpm |
| PAT to foot / peak | 234 ms (232-251) / 291 ms (288-305) |
| SpO2 | 99.2-99.4 % (ratio R about 0.45), uncalibrated |
| Counters | all 0 except one start-up gap |
| Electrode removed | HR and PAT flags clear, pulse rate continues |

The Web Bluetooth page was also seen working against the board (heart rate, SpO2, PAT, ECG and PPG waveforms at 255 records/s).

## Known limits (do not present these as measured facts)

- **SpO2 is uncalibrated** (generic Maxim curve). Calibrate `SPO2_COEF_A/B/C` against a reference oximeter before quoting values.
- **PAT is a trend indicator.** The ECG delay value was measured with the MAX30003 DHPF bypassed; the DHPF is enabled here and is documented as phase-corrected, so a small offset is possible. Foot-to-peak is only about 57 ms, shorter than typical for a finger PPG, so the PAT-to-foot value may be detected late on the upstroke.
- **PPG contact varies a lot** between recordings (pulse amplitude 0.3 % to 5 % of DC).
- **Occasional corrupted serial lines** (about 2 of 106 in one capture). Cause not found; BLE is unaffected.
- The on-board suites (`pio test -e esp32_test`, jumper GPIO25 to GPIO33) all passed on the real board; see `docs/VALIDATION_RESULTS.md`. Host tests (`pio test -e native`) pass, including the ones from `0803b91` and the perfusion tests.

## Verify after merging

```bash
pio test -e native
pio run -e esp32 -t upload
pio device monitor        # electrodes held, finger on PPG window, wait ~10 s
```

Expect valid vitals after about 10 s and `PAT to foot` near 230 ms (not near 110 ms). For the interrupt path, also run `pio run -e esp32_phase3 -t upload` and check that `polled` stays near 0 in the `#` stats lines (`tools/serial_logger.py` writes them to the `.log`).
