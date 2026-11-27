// The two MAX31865 + PT1000 channels, the ND210-SM02-R air speed sensor, humidity, dates and the clock.
#ifndef SENSORS_H
#define SENSORS_H
#include <stdbool.h>
#include <stdint.h>

#define RTD_FAULT_RANGE 0x01   // reading outside the PT1000 range, such as a short

void rtd_begin(void);    // both converters idle, bias off
void rtd_measure(void);  // bias on, one conversion on each channel (about 80 ms); then rtd_read each channel
void rtd_idle(void);     // bias off again until the next reading
// channel 0 or 1. Returns 0 and fills centi_c (deg C x 100), or returns a fault code.
// A MAX31865 fault register value is non-zero with bit 2 or above; RTD_FAULT_RANGE means out of range.
uint8_t rtd_read(uint8_t channel, int32_t *centi_c);
float rtd_to_celsius(float ohms);

// Relative humidity from dry-bulb and wet-bulb temperatures (deg C x 100). Returns false outside its valid range.
bool humidity_from_bulbs(int32_t dry_cC, int32_t wet_cC, uint16_t *centi_pct);
void sensors_set_pressure(float kpa);   // local air pressure, used for humidity and air density
// The humidity the same air would have at another temperature (same amount of water vapour). % x 100.
uint16_t humidity_at(int32_t from_dry_cC, uint16_t from_cPct, int32_t to_dry_cC);

// ND210-SM02-R on the pitot tube. Averages 8 measurements; returns false if it is missing or the data is bad.
bool airflow_read(int32_t *centi_pa);
// Air speed in cm/s from pitot pressure, using air density at this temperature and humidity.
int32_t air_speed_cms(int32_t centi_pa, int32_t dry_cC, uint16_t humidity_cPct);

typedef struct {
  uint16_t year;
  uint8_t month, day, hour, minute, second;
} DateTime;
bool date_is_valid(const DateTime *t);
uint32_t date_to_epoch(const DateTime *t);
void epoch_to_date(uint32_t epoch, DateTime *t);

// The clock is the PIC's Timer1 on a 32.768 kHz crystal. It has no backup battery, so it is not set after any restart.
bool clock_present(void);            // the crystal started
bool clock_is_set(void);             // false after every restart until clock_write
bool clock_read(uint32_t *epoch);    // false if the crystal has stopped
bool clock_write(const DateTime *t);
bool board_temperature(int16_t *centi_c);   // the PIC's own temperature: the electronics, deg C x 100

#endif
