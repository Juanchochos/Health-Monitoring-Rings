#pragma once

// Single source of truth for every GPIO, bus, and task assignment. Pin values
// are raw ESP32 GPIO numbers (the "Dxx"/"GPIOxx" labels on the NodeMCU-32S).

#if defined(BOARD_NODEMCU_32S)

  #define BOARD_NAME            "NodeMCU-32S (ESP32-WROOM-32)"

  #define PIN_ECG_CS            5     // VSPI CS   | Chip Select for the MAX30003 (strap pin, idles high)
  #define PIN_ECG_INTB          26    // Interrupt for the MAX30003 (open-drain, internal pull-up)
  #define PIN_PPG_INT           27    // Interrupt for the MAX30102 (open-drain, internal pull-up)

  #define PIN_ECG_SCK           18    // VSPI SCK  | Serial Clock for the MAX30003
  #define PIN_ECG_MOSI          23    // VSPI MOSI | Serial Master Out Slave In for the MAX30003
  #define PIN_ECG_MISO          19    // VSPI MISO | Serial Master In Slave Out for the MAX30003

  #define PIN_PPG_SDA           21    // Serial Data for the MAX30102
  #define PIN_PPG_SCL           22    // Serial Clock for the MAX30102

  #define PIN_STATUS_LED        2     // Onboard blue LED
  #define STATUS_LED_ON_LEVEL   HIGH  // HIGH means the LED is on when the pin is HIGH

  // On-board tests only (test_hw_irq_loopback): jumper GPIO 25 to GPIO 33.
  #define PIN_TEST_DRIVE        25
  #define PIN_TEST_SENSE        33

#else
  #error "Define BOARD_NODEMCU_32S (see platformio.ini)"
#endif

// ---- Buses ---------------------------------------------------------------
#define ECG_SPI_PORT            SPI         // VSPI on the ESP32
#define ECG_SPI_HZ              4000000UL   // MAX30003: SPI mode 0, max 12 MHz

#define PPG_I2C_PORT            Wire
#define PPG_I2C_HZ              400000UL
#define PPG_I2C_ADDR            0x57  // Default address for the MAX30102

// Wire RX buffer is 128 bytes on the ESP32; chunks must also be a multiple of
// the 6-byte MAX30102 Red+IR sample so no transaction ends mid-sample.
#define I2C_MAX_CHUNK_BYTES     96

// ---- Tasks ---------------------------------------------------------------
// Bluetooth (controller + NimBLE host task) runs alone on BLE_CORE. The edge
// ISRs, the acquisition/DSP tasks and Arduino loop() (the telemetry task,
// priority 1) run on APP_CORE, so radio work never delays an interrupt
// timestamp. BLE_CORE is not a setting: it must match where the prebuilt
// controller (sdkconfig) and NimBLE (nimconfig.h) pin their tasks, and
// ble_sink.cpp fails the build if it does not.
#define BLE_CORE                0
#define APP_CORE                1
#define TASK_PRIO_ACQ           5
#define TASK_PRIO_DSP           3
