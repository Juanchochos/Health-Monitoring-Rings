#pragma once

#include <stdint.h>

// Falling-edge interrupts with timestamps. The ISR reads hal_timestamp_now_us()
// as its first action, then calls the callback with that time. The GPIO ISR is
// installed on the core that first calls attach (core 1 from setup()), away
// from the Bluetooth stack on core 0. Callbacks run in ISR context: they must
// be IRAM_ATTR and may only use FreeRTOS FromISR calls.

typedef void (*hal_irq_edge_cb_t)(uint32_t t_edge_us);

#define HAL_IRQ_MAX_SLOTS 2

// slot: 0..HAL_IRQ_MAX_SLOTS-1, one per interrupt line. Enables the pin's
// internal pull-up (INTB/INT are open-drain).
bool hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb);

void hal_irq_detach(uint8_t pin);

bool hal_irq_pin_is_low(uint8_t pin);
