#include "hal_timestamp.h"

#include <Arduino.h>
#include <esp_timer.h>

void hal_timestamp_init(void) {}

uint32_t IRAM_ATTR hal_timestamp_now_us(void)
{
  return (uint32_t)esp_timer_get_time();
}
