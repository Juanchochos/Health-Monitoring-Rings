#include "hal_irq.h"

#include <Arduino.h>

#include "hal_timestamp.h"

namespace {

using isr_fn_t = void (*)(void);

hal_irq_edge_cb_t g_cbs[HAL_IRQ_MAX_SLOTS];

void IRAM_ATTR trampoline0() { g_cbs[0](hal_timestamp_now_us()); }
void IRAM_ATTR trampoline1() { g_cbs[1](hal_timestamp_now_us()); }

const isr_fn_t kTrampolines[HAL_IRQ_MAX_SLOTS] = {trampoline0, trampoline1};

}  // namespace

bool hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb)
{
  if (slot >= HAL_IRQ_MAX_SLOTS || cb == nullptr ||
      digitalPinToInterrupt(pin) == NOT_AN_INTERRUPT) {
    return false;
  }
  g_cbs[slot] = cb;
  pinMode(pin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(pin), kTrampolines[slot], FALLING);
  return true;
}

void hal_irq_detach(uint8_t pin)
{
  detachInterrupt(digitalPinToInterrupt(pin));
}

bool hal_irq_pin_is_low(uint8_t pin)
{
  return digitalRead(pin) == LOW;
}
