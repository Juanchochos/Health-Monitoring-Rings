#include "hal_spi.h"

#include <Arduino.h>
#include <SPI.h>

#include "board_config.h"

static const SPISettings kEcgSpiSettings(ECG_SPI_HZ, MSBFIRST, SPI_MODE0);

void hal_spi_init(void)
{
  pinMode(PIN_ECG_CS, OUTPUT);
  digitalWrite(PIN_ECG_CS, HIGH);

  // CS is driven manually (-1), so a command and its burst share one CS window.
  ECG_SPI_PORT.begin(PIN_ECG_SCK, PIN_ECG_MISO, PIN_ECG_MOSI, -1);
}

void hal_spi_select(void)
{
  ECG_SPI_PORT.beginTransaction(kEcgSpiSettings);
  digitalWrite(PIN_ECG_CS, LOW);
}

void hal_spi_deselect(void)
{
  digitalWrite(PIN_ECG_CS, HIGH);
  ECG_SPI_PORT.endTransaction();
}

void hal_spi_transfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
  static const uint8_t kZeros[32] = {0};
  while (len > 0) {
    const size_t n = len < sizeof(kZeros) ? len : sizeof(kZeros);
    ECG_SPI_PORT.transferBytes(tx ? tx : kZeros, rx, (uint32_t)n);
    if (tx) {
      tx += n;
    }
    if (rx) {
      rx += n;
    }
    len -= n;
  }
}
