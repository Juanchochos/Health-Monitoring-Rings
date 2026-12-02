#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ppg_processor.h"

#ifdef __cplusplus
extern "C" {
#endif

// Perfusion index: PI = 100 * AC / DC of an IR beat, where AC is the beat's
// trough-to-peak swing on the bandpassed signal and DC its baseline (both from
// ppg_processor). The output is the median PI of the last PERFUSION_HISTORY
// beats. It is a relative signal-quality measure (it falls with firm pressure
// and with poor contact); it is not calibrated.

#define PERFUSION_HISTORY 8
#define PERFUSION_MIN_BEATS 3

typedef struct {
  float hist[PERFUSION_HISTORY];
  uint8_t count;
  uint8_t pos;
} perfusion_t;

void perfusion_reset(perfusion_t *p);

// Returns true when the beat was usable (positive AC and DC) and was recorded.
bool perfusion_add(perfusion_t *p, const ppg_beat_t *beat);

// Returns false until PERFUSION_MIN_BEATS beats are available.
bool perfusion_get(const perfusion_t *p, float *pi_pct);

#ifdef __cplusplus
}
#endif
