#include "perfusion.h"

#include <string.h>

#include "dsp_util.h"

void perfusion_reset(perfusion_t *p)
{
  memset(p, 0, sizeof(*p));
}

bool perfusion_add(perfusion_t *p, const ppg_beat_t *beat)
{
  if (!(beat->dc > 0.0f) || !(beat->ac_pp > 0.0f)) {
    return false;
  }
  p->hist[p->pos] = 100.0f * beat->ac_pp / beat->dc;
  p->pos = (uint8_t)((p->pos + 1) % PERFUSION_HISTORY);
  if (p->count < PERFUSION_HISTORY) {
    p->count++;
  }
  return true;
}

bool perfusion_get(const perfusion_t *p, float *pi_pct)
{
  if (p->count < PERFUSION_MIN_BEATS) {
    return false;
  }
  if (pi_pct) {
    *pi_pct = dsp_median(p->hist, p->count);
  }
  return true;
}
