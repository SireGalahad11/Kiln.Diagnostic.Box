#ifndef SIM_PINS_H
#define SIM_PINS_H

#define CS_RTD1(v) ((void)(v))
#define CS_RTD2(v) ((void)(v))
#define CS_FLASH(v) ((void)(v))

#define SPI_SCK(v) ((void)(v))
#define SPI_MOSI(v) ((void)(v))
#define SPI_MISO() (0)

#define I2C_SCL_LOW() ((void)0)
#define I2C_SCL_RELEASE() ((void)0)
#define I2C_SDA_LOW() ((void)0)
#define I2C_SDA_RELEASE() ((void)0)
#define I2C_SCL_READ() (1)
#define I2C_SDA_READ() (1)
#define I2C_DELAY() ((void)0)

#endif
