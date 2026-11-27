// SPI and I2C done in software on plain pins, so they depend on no peripheral or PPS setup.
#ifndef BUS_H
#define BUS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

uint8_t spi_byte(uint8_t out);        // SPI mode 3, shared by the FRAM and both MAX31865s

bool i2c_write(uint8_t addr, uint8_t reg, const uint8_t *data, uint8_t n);
bool i2c_read_only(uint8_t addr, uint8_t *data, uint8_t n);   // for chips with no register address

#endif
