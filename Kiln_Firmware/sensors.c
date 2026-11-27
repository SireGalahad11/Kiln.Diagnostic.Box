#include "sensors.h"

#include <math.h>

#include "bus.h"
#include "hal.h"

// ---- MAX31865: 4-wire PT1000, 4.3k reference ----
// Each PT1000 has 4 wires: FORCE+ and RTDIN+ on one end of the element, RTDIN- and FORCE- on the other, and
// FORCE2 tied to FORCE+. The bias current flows through the FORCE wires and the voltage is sensed on the
// separate RTDIN wires, which carry no current, so the cable's resistance drops out of the reading. That matters in
// the kiln: 1 ohm of cable would read about 0.26 C high on a 2-wire PT1000.
// Config bit 4 (3-wire) stays 0: the MAX31865 uses the same setting for 2-wire and 4-wire; only the wiring differs.
#define RTD_REG_CONFIG 0x00
#define RTD_REG_MSB    0x01
#define RTD_REG_FAULT  0x07
// Low power: between readings the bias is off and the converter is idle (normally-off mode). Each reading turns
// the bias on, waits for it to settle, runs one conversion, then turns the bias off again: about 80 ms per 30 s.
#define RTD_CONFIG_OFF 0x00   // bias off, normally-off (no conversions), 2- or 4-wire (bit 4 = 0), 60 Hz filter
#define RTD_CONFIG_BIAS 0x80  // bias on, normally-off
#define RTD_ONE_SHOT   0x20   // start one conversion (with the bias on)
#define RTD_BIAS_MS    10     // bias settling before a conversion (MAX31865: about 10.5 time constants of the
                              // input filter; 10 ms is ample for the 10 nF filter caps C4/C5)
#define RTD_CONVERT_MS 70     // one conversion with the 60 Hz filter takes up to about 66 ms
#define RTD_FAULT_CLR  0x02
#define R_REF          4300.0f
#define RTD_MIN_OHMS   180.0f    // below -200 C
#define RTD_MAX_OHMS   3910.0f   // above 850 C

static void rtd_select(uint8_t channel, uint8_t level) {
  if (channel == 0) CS_RTD1(level);
  else CS_RTD2(level);
}

static void rtd_write(uint8_t channel, uint8_t reg, uint8_t value) {
  rtd_select(channel, 0);
  spi_byte(reg | 0x80);
  spi_byte(value);
  rtd_select(channel, 1);
}

static void rtd_regs(uint8_t channel, uint8_t reg, uint8_t *out, uint8_t n) {
  rtd_select(channel, 0);
  spi_byte(reg);
  for (uint8_t i = 0; i < n; i++) out[i] = spi_byte(0);
  rtd_select(channel, 1);
}

void rtd_begin(void) {
#ifdef MPLAB_SIM_DEMO
  return;
#endif

  rtd_write(0, RTD_REG_CONFIG, RTD_CONFIG_OFF | RTD_FAULT_CLR);
  rtd_write(1, RTD_REG_CONFIG, RTD_CONFIG_OFF | RTD_FAULT_CLR);
}

// Both channels measure together: bias on, settle, one conversion each, then the results wait in the chips until
// rtd_read. rtd_idle turns the bias off again.
void rtd_measure(void) {
#ifdef MPLAB_SIM_DEMO
  return;
#endif

  rtd_write(0, RTD_REG_CONFIG, RTD_CONFIG_BIAS);
  rtd_write(1, RTD_REG_CONFIG, RTD_CONFIG_BIAS);
  hal_delay_ms(RTD_BIAS_MS);
  rtd_write(0, RTD_REG_CONFIG, RTD_CONFIG_BIAS | RTD_ONE_SHOT);
  rtd_write(1, RTD_REG_CONFIG, RTD_CONFIG_BIAS | RTD_ONE_SHOT);
  hal_delay_ms(RTD_CONVERT_MS);
}

void rtd_idle(void) {
#ifdef MPLAB_SIM_DEMO
  return;
#endif

  rtd_write(0, RTD_REG_CONFIG, RTD_CONFIG_OFF);
  rtd_write(1, RTD_REG_CONFIG, RTD_CONFIG_OFF);
}

float rtd_to_celsius(float ohms) {
  const float A = 3.9083e-3f, B = -5.775e-7f;
  float t = (-A + sqrtf(A * A - 4.0f * B * (1.0f - ohms / 1000.0f))) / (2.0f * B);
  if (t >= 0.0f) return t;
  float r = ohms / 10.0f;   // below 0 C: polynomial for a 100 ohm scale, good to about 0.05 C
  float r2 = r * r, r3 = r2 * r, r4 = r3 * r, r5 = r4 * r;
  return -242.02f + 2.2228f * r + 2.5859e-3f * r2 - 4.8260e-6f * r3 - 2.8183e-8f * r4 + 1.5243e-10f * r5;
}

uint8_t rtd_read(uint8_t channel, int32_t *centi_c) {
#ifdef MPLAB_SIM_DEMO
  uint32_t m = hal_millis()/60000UL;
  if (m>120) m=120;
  *centi_c = channel ? 4200L + (3500L*m)/120 : 4500L + (8170L*m)/120;
  return 0;
#endif

  uint8_t b[2], fault;
  rtd_regs(channel, RTD_REG_MSB, b, 2);
  uint16_t raw = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
  if (raw & 1) {
    rtd_regs(channel, RTD_REG_FAULT, &fault, 1);
    rtd_write(channel, RTD_REG_CONFIG, RTD_CONFIG_OFF | RTD_FAULT_CLR);
    return fault ? fault : RTD_FAULT_RANGE;
  }
  float ohms = (float)(raw >> 1) * R_REF / 32768.0f;
  if (ohms < RTD_MIN_OHMS || ohms > RTD_MAX_OHMS) return RTD_FAULT_RANGE;
  float c = rtd_to_celsius(ohms) * 100.0f;
  *centi_c = (int32_t)(c + (c >= 0.0f ? 0.5f : -0.5f));
  return 0;
}

// ---- Humidity from the dry and wet bulbs ----
static float pressure_kpa = 101.325f;   // sea level until set with the p command

void sensors_set_pressure(float kpa) { pressure_kpa = kpa; }

static float saturation_kpa(float c) { return 0.6108f * expf(17.27f * c / (c + 237.3f)); }

uint16_t humidity_at(int32_t from_dry_cC, uint16_t from_cPct, int32_t to_dry_cC) {
  float vapour = (float)from_cPct * saturation_kpa((float)from_dry_cC / 100.0f);   // kPa x 10000
  float rh = vapour / saturation_kpa((float)to_dry_cC / 100.0f);
  if (rh > 10000.0f) rh = 10000.0f;
  return (uint16_t)(rh + 0.5f);
}

// The wet bulb can reach about 100 C (water boiling at 1 atm) in a 260 F kiln with very wet air, so it is accepted up
// to WET_MAX_C, which leaves room for probe tolerance and lower kiln pressure. Above that the wick must be dry or the
// probe faulty.
#define WET_MAX_C 105.0f

bool humidity_from_bulbs(int32_t dry_cC, int32_t wet_cC, uint16_t *centi_pct) {
  float dry = (float)dry_cC / 100.0f, wet = (float)wet_cC / 100.0f;
  if (wet <= 0.0f || wet > WET_MAX_C || dry > 150.0f || wet > dry + 1.0f) return false;
  if (wet > dry) wet = dry;
  // Psychrometer equation for a wick in moving air
  float vapour = saturation_kpa(wet) - 0.00066f * (1.0f + 0.00115f * wet) * pressure_kpa * (dry - wet);
  float rh = 10000.0f * vapour / saturation_kpa(dry);
  if (rh < 0.0f) rh = 0.0f;
  if (rh > 10000.0f) rh = 10000.0f;
  *centi_pct = (uint16_t)(rh + 0.5f);
  return true;
}

// ---- Differential pressure: Superior ND210-SM02-R ----
#define PITOT_CP 0.84f
// Superior ND210-SM02-R, I2C address 0x28, +/-2 inH2O.
bool airflow_read(int32_t *centi_pa) {
#ifdef MPLAB_SIM_DEMO
  *centi_pa = 30500L;
  return true;
#endif

  uint8_t rate=1, b[12];
  int32_t sum=0;
  if (!i2c_write(0x28,0xB4,&rate,1)) return false;
  hal_delay_ms(150);
  if (!i2c_read_only(0x28,b,2)) return false;
  hal_delay_ms(50);
  for (uint8_t i=0;i<8;i++) {
    if (!i2c_read_only(0x28,b,12)) return false;
    if (b[4]!='N'||b[5]!='D'||b[6]!='2'||b[7]!='1'||b[8]!='0'||b[9]!=0) return false;
    int16_t raw=(int16_t)(((uint16_t)b[0]<<8)|b[1]);
    if (raw>29491 || raw< -29491) return false;
    sum+=raw;
    hal_delay_ms(50);
  }
  float v=(float)sum*49817.78f/(8.0f*29491.2f);
  *centi_pa=(int32_t)(v+(v>=0?0.5f:-0.5f));
  return true;
}

int32_t air_speed_cms(int32_t centi_pa, int32_t dry_cC, uint16_t humidity_cPct) {
  float dp = (float)centi_pa / 100.0f, kelvin = (float)dry_cC / 100.0f + 273.15f;
  float vapour = (float)humidity_cPct / 10000.0f * saturation_kpa((float)dry_cC / 100.0f) * 1000.0f;
  float density = (pressure_kpa * 1000.0f - 0.378f * vapour) / (287.05f * kelvin);
  float speed = PITOT_CP * sqrtf(2.0f * fabsf(dp) / density) * 100.0f;
  int32_t cms = (int32_t)(speed + 0.5f);
  return dp < 0.0f ? -cms : cms;   // negative: air is flowing the other way
}

// ---- Dates ----
#define EPOCH_2000 946684800UL

static uint8_t days_in_month(uint16_t year, uint8_t month) {
  static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2 && (year % 4) == 0) return 29;   // true for every year from 2000 to 2099
  return days[month - 1];
}

bool date_is_valid(const DateTime *t) {
  return t->year >= 2000 && t->year <= 2099 && t->month >= 1 && t->month <= 12 && t->day >= 1 &&
         t->day <= days_in_month(t->year, t->month) && t->hour < 24 && t->minute < 60 && t->second < 60;
}

uint32_t date_to_epoch(const DateTime *t) {
  uint32_t days = t->day - 1;
  for (uint16_t y = 2000; y < t->year; y++) days += (y % 4) ? 365 : 366;
  for (uint8_t m = 1; m < t->month; m++) days += days_in_month(t->year, m);
  return EPOCH_2000 + days * 86400UL + t->hour * 3600UL + t->minute * 60UL + t->second;
}

void epoch_to_date(uint32_t epoch, DateTime *t) {
  uint32_t s = epoch >= EPOCH_2000 ? epoch - EPOCH_2000 : 0;
  uint32_t days = s / 86400UL;
  s %= 86400UL;
  t->hour = (uint8_t)(s / 3600UL);
  t->minute = (uint8_t)((s / 60UL) % 60UL);
  t->second = (uint8_t)(s % 60UL);
  t->year = 2000;
  for (;;) {
    uint16_t len = (t->year % 4) ? 365 : 366;
    if (days < len) break;
    days -= len;
    t->year++;
  }
  t->month = 1;
  while (days >= days_in_month(t->year, t->month)) days -= days_in_month(t->year, t->month++);
  t->day = (uint8_t)(days + 1);
}

// ---- Clock: the PIC's Timer1 on the 32.768 kHz crystal (see hal_pic18.c) ----
bool clock_present(void) { return hal_clock_start(); }
bool clock_is_set(void) { return hal_clock_is_set(); }
bool clock_read(uint32_t *epoch) { return hal_clock_get(epoch); }
bool clock_write(const DateTime *t) { return date_is_valid(t) && hal_clock_set(date_to_epoch(t)); }

// The PIC's temperature indicator. The PIC sits on the board, so it is the temperature of the electronics.
bool board_temperature(int16_t *centi_c) { return hal_board_temp(centi_c); }
