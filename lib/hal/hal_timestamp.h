#pragma once

#include <stdint.h>

// Free-running 32-bit, 1 MHz timebase: the low 32 bits of esp_timer_get_time().
// Wraps every ~71.6 min; compare timestamps with unsigned subtraction only.

// esp_timer starts at boot; kept so callers do not depend on the timer source.
void hal_timestamp_init(void);

// Current time. Safe from tasks and ISRs (lives in IRAM).
uint32_t hal_timestamp_now_us(void);
