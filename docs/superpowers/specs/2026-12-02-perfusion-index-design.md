# Perfusion index (PI): design

Approved by the user on 2026-12-02 (transport: custom status packet; display: tile only).

## Definition

PI = 100 x ac_pp / dc for each detected IR beat (`ppg_beat_t`, from `ppg_processor`). The reported value is the median of the last 8 beats. It is valid after 3 beats and only while a finger is present; it resets when the finger is removed or placed. `ac_pp` is the trough-to-peak swing of the 0.5 to 5 Hz bandpassed pulse and `dc` is the baseline after removing a straight line between beat feet, so PI is slightly different from the 1.2 s peak-to-peak AC/DC in `tools/validation_metrics.py`. It is a relative signal-quality measure, not calibrated.

## Firmware

- `lib/dsp/perfusion.c/.h`: `perfusion_t` beat history, `perfusion_add`, `perfusion_get`, `perfusion_reset`. Reuses `dsp_median`.
- `dsp_pipeline.c`: `handle_ir_beat` feeds it; `update_finger` resets it; `current_flags` sets `VITALS_FLAG_PI_VALID` (0x40) when the finger is present, warm-up is done and the tracker has enough beats; `dsp_pipeline_get_vitals` fills `vitals_t.pi_pct`.
- `telemetry_status_t.pi_x100` (u16, PI in 0.01 %, clamped to 655.35 %), filled in `phase4.cpp` from the latest vitals (0 when not valid).
- Serial `V,` line: `pi_pct` column appended after `flags` so existing columns do not move.

## Protocol

Custom status characteristic grows from 21 to 23 bytes: `... i2c_errors (u16), pi_x100 (u16)`. The value is meaningful only when the status flags byte has `PI_VALID`. Status is sent every 5 s (`STATS_PERIOD_MS`), so PI on the page refreshes every 5 s.

## Website

- `decode.js`: `FLAG.PI_VALID`, `decodeStatus` returns `piPct` (null when the packet is the old 21-byte one or PI is not valid). Old firmware still decodes.
- `app.js`/`index.html`: a "Perfusion index" tile in %, `--` when not valid or stale, with the note "relative signal quality, not calibrated".

## Tests

- New host suite `test_perfusion` (history, minimum beats, median outlier rejection, bad beats ignored, reset).
- `test_pat`: full pipeline with synthetic PPG of known perfusion: PI scales with perfusion, flag set with finger on, cleared on finger removal.
- `test_ble_payload`: new status layout (23 bytes).
- `webapp/decode.test.mjs`: same byte vectors, plus old-length status.
- All PlatformIO environments must build.

## Out of scope

Quality labels, trend line, standard PLX Pulse Amplitude Index field.
