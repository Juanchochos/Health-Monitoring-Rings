#pragma once

// Application tunables. Board wiring lives in board_config.h; this file holds
// sensor settings, DSP parameters, and telemetry options only.

// ---- MAX30003 ECG -----------------------------------------------------------
// Output data rate of the ECG AFE in samples per second (FMSTR = 32768 Hz).
#define ECG_SAMPLE_RATE_HZ        256     // 128, 256 or 512
// Analog front-end gain in V/V. Higher = bigger signal but clips sooner.
#define ECG_GAIN_VV               20      // 20, 40, 80 or 160; tune from Phase 2 traces
// 1 = enable the chip's own 0.5 Hz digital high-pass (removes DC and baseline drift).
#define ECG_ONCHIP_DHPF_ENABLE    1
// Chip's digital low-pass cutoff in Hz (0 bypasses it). Limits high-frequency noise.
#define ECG_ONCHIP_DLPF_HZ        40      // 0 (bypass), 40, 100 or 150
// 1 = swap INP/INN in the input mux, flipping the ECG polarity.
#define ECG_INVERT_POLARITY       0
// Lead-off detection current in nA pushed through the electrodes (0 = off).
#define ECG_DCLOFF_IMAG_NA        5       // 0 (off), 5, 10, 20, 50, 100
// Voltage threshold in mV above which an electrode is declared "off".
#define ECG_DCLOFF_VTH_MV         500     // 300, 400, 450, 500
// Number of unread samples in the ECG FIFO that makes INTB assert.
#define ECG_FIFO_THRESHOLD        16      // 1-32

// Pipeline latency of the MAX30003 decimation/DLPF chain, subtracted from every
// ECG timestamp so the ECG is placed at the moment the signal was really present.
// Value for 256 sps, FMSTR 32768 Hz, 40 Hz DLPF: 113.610 ms (Analog Devices app
// note "Chips to Measure ECG and PPG with Temporal Correlation", Table 1; it
// includes the 1.003 ms ADC delay and is referenced to the INTB edge). That table
// was measured with the DHPF bypassed; the DHPF is phase-corrected, so any
// difference with it enabled is expected to be small but is not documented.
// Recompute it if ECG_SAMPLE_RATE_HZ or ECG_ONCHIP_DLPF_HZ change.
#define ECG_AFE_LATENCY_US        113610

// ---- MAX30102 PPG -----------------------------------------------------------
// Output data rate of the PPG sensor in samples per second.
#define PPG_SAMPLE_RATE_HZ        100     // 50, 100, 200, 400 (411 us pulse width)
// LED pulse width in microseconds. Longer = more light collected, higher resolution.
#define PPG_PULSE_WIDTH_US        411     // 69, 118, 215, 411
// Full-scale range of the photodiode ADC in nA. Higher range avoids saturation.
#define PPG_ADC_RANGE_NA          4096    // 2048, 4096, 8192, 16384
// Red LED drive current register value (0.2 mA per step).
#define PPG_LED_RED_PA            0x24    // 0.2 mA/LSB -> 7.2 mA
// IR LED drive current register value (0.2 mA per step).
#define PPG_LED_IR_PA             0x24
// On-chip averaging: samples averaged into one output sample (trades rate for noise).
#define PPG_SAMPLE_AVG            1       // 1, 2, 4, 8, 16, 32
// Free FIFO slots left when the almost-full interrupt fires.
#define PPG_FIFO_A_FULL           15      // free slots left when INT fires -> 17 samples
// Samples waiting in the PPG FIFO when INT fires (derived from the line above).
#define PPG_FIFO_THRESHOLD        (32 - PPG_FIFO_A_FULL)
// Pipeline latency of the PPG sensor, subtracted from PPG timestamps. The MAX30102
// datasheet gives no figure; a sample is written right after its LED pulse and
// conversion (about the pulse width, 0.4 ms), far below the ~10 ms sample period
// and the other timing errors, so it is left at 0.
#define PPG_AFE_LATENCY_US        0

// ---- Ring buffers (power of two) --------------------------------------------
// Capacity of the ECG sample queue between acquisition and DSP.
#define RB_ECG_CAPACITY           1024    // 4 s at 256 Hz
// Capacity of each PPG sample queue (Red and IR).
#define RB_PPG_CAPACITY           512     // 5 s at 100 Hz

// ---- Timestamp reconstruction -----------------------------------------------
// Smoothing factor of the running estimate of each sensor's real sample period.
#define TS_RECON_EMA_ALPHA        0.1f
// Period measurements further than this fraction from nominal are ignored.
#define TS_RECON_MAX_DEVIATION    0.05f   // reject edge-derived periods off by > 5 %

// ---- DSP: ECG ---------------------------------------------------------------
// 1 = run the software high-pass + low-pass bandpass on the ECG.
#define ECG_SW_BANDPASS_ENABLE    1
// Software high-pass corner (Hz): removes baseline wander.
#define ECG_HPF_HZ                0.5f
// Software low-pass corner (Hz): removes high-frequency noise.
#define ECG_LPF_HZ                40.0f
// 1 = enable the powerline notch filter.
#define ECG_NOTCH_ENABLE          1
// Powerline frequency to notch out.
#define ECG_NOTCH_HZ              60.0f   // 50.0f outside the Americas
// Notch sharpness: higher Q = narrower notch.
#define ECG_NOTCH_Q               30.0f
// Frequency at which filter delay is measured and compensated in R-peak timing.
#define ECG_DELAY_REF_HZ          10.0f   // QRS energy band centre for delay compensation

// ---- DSP: PPG ---------------------------------------------------------------
// Low-pass corner (Hz) used to track the slowly varying DC level.
#define PPG_DC_LPF_HZ             0.3f
// Bandpass low corner (Hz) for the pulsatile (AC) component; used for beat detection.
#define PPG_BP_LO_HZ              0.5f
// Bandpass high corner (Hz) for the pulsatile (AC) component.
#define PPG_BP_HI_HZ              5.0f
// Low-pass corner (Hz) of the signal used to time the foot and peak.
#define PPG_TIMING_LPF_HZ         8.0f    // foot/peak timing; 5 Hz widens the upstroke (~4 ms bias)
// Frequency at which PPG filter delay is measured and compensated.
#define PPG_DELAY_REF_HZ          1.5f    // pulse fundamental for delay compensation
// IR DC level (raw counts) above which a finger is considered present.
#define PPG_FINGER_DC_MIN         50000.0f  // IR DC counts (18-bit) that indicate a finger

// ---- Biometrics ---------------------------------------------------------------
// Shortest accepted delay from R-peak to PPG foot (us); matches outside this are rejected.
#define PAT_MIN_US                100000UL
// Longest accepted delay from R-peak to PPG foot (us).
#define PAT_MAX_US                600000UL
// SpO2 = A*R^2 + B*R + C, where R is the red/IR ratio of ratios. Generic Maxim
// curve, not calibrated for this hardware. On a healthy finger R is about 0.55
// (SpO2 about 98 %). To calibrate: log R (vitals output) next to a reference
// fingertip oximeter at several readings (rest, then breath-hold), fit A, B, C.
#define SPO2_COEF_A               (-45.060f)
#define SPO2_COEF_B               30.354f
#define SPO2_COEF_C               94.845f
// A value is reported only after this much time with good contact...
#define WARMUP_US                 3000000UL
// ...and at least this many beats have been detected.
#define WARMUP_BEATS              3

// ---- Telemetry ----------------------------------------------------------------
// Baud rate of the CP2102 USB-serial link; the monitor and logger must match.
#define SERIAL_BAUD               115200
// 1 = drop the timestamp column so the Arduino Serial Plotter can graph the CSV.
#define CSV_PLOTTER_MODE          0
// How often (ms) the '#' statistics line is printed.
#define STATS_PERIOD_MS           5000
// How often (ms) a vitals summary is produced in Phase 4.
#define VITALS_PERIOD_MS          1000

// The options below can also be overridden per environment with -D flags.
// Serial output mode choices for TELEMETRY_SERIAL_MODE:
#define TELEM_SERIAL_VITALS       0       // 1 Hz vitals + per-beat lines
#define TELEM_SERIAL_RAW          1       // Phase 2 style timestamp,ecg,red,ir
#ifndef TELEMETRY_SERIAL_MODE
// Which of the two serial formats Phase 4 prints.
#define TELEMETRY_SERIAL_MODE     TELEM_SERIAL_VITALS
#endif

#ifndef BLE_ENABLE
// 1 = start the Bluetooth stack and its services in Phase 4.
#define BLE_ENABLE                1
#endif
// Name shown when scanning for the device.
#define BLE_DEVICE_NAME           "CardioRing"
#ifndef BLE_RAW_STREAM_ENABLE
// 1 = also offer raw waveforms over BLE (needs a large MTU; ESP32 is BLE 4.2, 1M PHY only).
// Raw records are only produced while a client subscribes, so idle cost is nil.
// The web app in webapp/ uses this stream for its waveform plots.
#define BLE_RAW_STREAM_ENABLE     1       // requests a 247-byte MTU on connect
#endif
