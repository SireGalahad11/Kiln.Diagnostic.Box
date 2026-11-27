#include "bus.h"
#include "hal.h"

// Mode 3, which both the MB85RS4MTY (modes 0 and 3) and the MAX31865 (modes 1 and 3) accept. SCK idles high.
// The chips change their output on the falling edge and read on the rising edge.
uint8_t spi_byte(uint8_t out) {
  uint8_t in = 0;
  for (uint8_t i = 0; i < 8; i++) {
    SPI_SCK(0);
    SPI_MOSI((out & 0x80) ? 1 : 0);
    out <<= 1;
    SPI_SCK(1);
    in <<= 1;
    if (SPI_MISO()) in |= 1;
  }
  return in;
}

static bool i2c_timeout;
static void scl_high(void) {
  I2C_SCL_RELEASE();
  for (uint16_t i=0; i<250; i++) {
    if (I2C_SCL_READ()) return;
    I2C_DELAY();
  }
  i2c_timeout=true;
}

static void i2c_start(void) {
  I2C_SDA_RELEASE();
  scl_high();
  I2C_DELAY();
  I2C_SDA_LOW();
  I2C_DELAY();
  I2C_SCL_LOW();
}

static void i2c_stop(void) {
  I2C_SDA_LOW();
  I2C_DELAY();
  scl_high();
  I2C_DELAY();
  I2C_SDA_RELEASE();
  I2C_DELAY();
}

// Returns true if the chip acknowledged.
static bool i2c_put(uint8_t b) {
  for (uint8_t i = 0; i < 8; i++) {
    if (b & 0x80) I2C_SDA_RELEASE();
    else I2C_SDA_LOW();
    b <<= 1;
    I2C_DELAY();
    scl_high();
    I2C_DELAY();
    I2C_SCL_LOW();
  }
  I2C_SDA_RELEASE();
  I2C_DELAY();
  scl_high();
  I2C_DELAY();
  bool ack = !I2C_SDA_READ();
  I2C_SCL_LOW();
  return ack;
}

static uint8_t i2c_get(bool more) {
  uint8_t b = 0;
  I2C_SDA_RELEASE();
  for (uint8_t i = 0; i < 8; i++) {
    I2C_DELAY();
    scl_high();
    I2C_DELAY();
    b <<= 1;
    if (I2C_SDA_READ()) b |= 1;
    I2C_SCL_LOW();
  }
  if (more) I2C_SDA_LOW();
  I2C_DELAY();
  scl_high();
  I2C_DELAY();
  I2C_SCL_LOW();
  I2C_SDA_RELEASE();
  return b;
}

bool i2c_write(uint8_t addr, uint8_t reg, const uint8_t *data, uint8_t n) {
  i2c_timeout=false;
  i2c_start();
  bool ok = i2c_put((uint8_t)(addr << 1)) && i2c_put(reg);
  for (uint8_t i = 0; ok && i < n; i++) ok = i2c_put(data[i]);
  i2c_stop();
  return ok && !i2c_timeout;
}

bool i2c_read_only(uint8_t addr, uint8_t *data, uint8_t n) {
  i2c_timeout=false;
  i2c_start();
  bool ok = i2c_put((uint8_t)((addr << 1) | 1));
  for (uint8_t i = 0; ok && i < n; i++) data[i] = i2c_get(i + 1 < n);
  i2c_stop();
  return ok && !i2c_timeout;
}
