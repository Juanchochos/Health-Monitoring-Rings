// Diagnostic: why does the MAX30102 INT line sit low?
// Configures only the PPG, then every 200 ms prints the INT pin level before and
// after reading INT_STATUS_1 and after draining the FIFO, plus the interrupt
// status, enable registers, FIFO pointers and a falling-edge counter.
//
//   pio run -e esp32_ppgint_diag -t upload
//   pio device monitor        (115200)
//
// Columns:
//   pin0/pin1/pin2 = GPIO level (1 = high) before status read / after status read /
//                    after FIFO drain
//   s1 = INT_STATUS_1 (bit7 A_FULL, bit6 PPG_RDY, bit5 ALC_OVF, bit0 PWR_RDY)
//   s2 = INT_STATUS_2, en1/en2 = INT_ENABLE registers
//   wr/ovf/rd = FIFO pointers before draining, n = samples drained
//   edges = falling edges counted on the pin since boot

#include <Arduino.h>

#include "app.h"
#include "app_config.h"
#include "board_config.h"
#include "hal_led.h"
#include "max30102/max30102.h"
#include "max30102/max30102_regs.h"
#include "sensor_setup.h"

namespace {

volatile uint32_t g_edges = 0;

void IRAM_ATTR on_edge() { g_edges = g_edges + 1; }

}  // namespace

void ppg_int_diag_setup()
{
  Serial.begin(SERIAL_BAUD);
  uint32_t start = millis();
  while (!Serial && millis() - start < 3000) {
    delay(10);
  }
  hal_led_init();

  max30102_init_bus();
  if (!sensors_configure_ppg()) {
    Serial.println("# FATAL: MAX30102 configuration failed");
    hal_led_halt_with_code(kBlinkPpgConfigFail);
  }

  pinMode(PIN_PPG_INT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_PPG_INT), on_edge, FALLING);

  uint8_t en1 = 0, en2 = 0, fifo_cfg = 0, mode = 0, spo2 = 0;
  max30102_read_reg(MAX30102_REG_INT_ENABLE_1, &en1);
  max30102_read_reg(MAX30102_REG_INT_ENABLE_2, &en2);
  max30102_read_reg(MAX30102_REG_FIFO_CONFIG, &fifo_cfg);
  max30102_read_reg(MAX30102_REG_MODE_CONFIG, &mode);
  max30102_read_reg(MAX30102_REG_SPO2_CONFIG, &spo2);
  Serial.println("# PPG INT diagnostic");
  Serial.printf("# readback: INT_ENABLE_1=0x%02X INT_ENABLE_2=0x%02X FIFO_CONFIG=0x%02X "
                "MODE=0x%02X SPO2=0x%02X (expect 80 00 0F 03 and the SPO2 config you set)\n",
                en1, en2, fifo_cfg, mode, spo2);
  Serial.println("# t_ms pin0 pin1 pin2 s1 s2 wr ovf rd n edges");
}

void ppg_int_diag_loop()
{
  static uint32_t last_ms = 0;
  if (millis() - last_ms < 200) {
    return;
  }
  last_ms = millis();

  int pin0 = digitalRead(PIN_PPG_INT);

  uint8_t s1 = 0xEE, s2 = 0xEE;
  max30102_read_reg(MAX30102_REG_INT_STATUS_1, &s1);
  int pin1 = digitalRead(PIN_PPG_INT);
  max30102_read_reg(MAX30102_REG_INT_STATUS_2, &s2);

  uint8_t wr = 0xEE, ovf = 0xEE, rd = 0xEE;
  max30102_read_reg(MAX30102_REG_FIFO_WR_PTR, &wr);
  max30102_read_reg(MAX30102_REG_OVF_COUNTER, &ovf);
  max30102_read_reg(MAX30102_REG_FIFO_RD_PTR, &rd);

  uint32_t red[MAX30102_FIFO_DEPTH], ir[MAX30102_FIFO_DEPTH];
  max30102_fifo_result_t res = max30102_read_fifo(red, ir, MAX30102_FIFO_DEPTH);
  int pin2 = digitalRead(PIN_PPG_INT);

  Serial.printf("%lu %d %d %d 0x%02X 0x%02X %u %u %u %u %lu\n", (unsigned long)millis(), pin0,
                pin1, pin2, s1, s2, wr, ovf, rd, res.count, (unsigned long)g_edges);
}
