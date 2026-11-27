// MB85RS4MTY 512 KB FRAM, used as an append-only log of fixed 32-byte records.
// Every record ends with a CRC-16 of its other 30 bytes. A record damaged in the FRAM (most often one that was
// being written when the power failed) fails the check, so it is never mistaken for a real reading.
#ifndef FLASH_LOG_H
#define FLASH_LOG_H
#include <stdbool.h>
#include <stdint.h>

#define RECORD_MAGIC 0x4B4C
#define FLAG_RTD1 1
#define FLAG_RTD2 2
// (4 is not used)
#define FLAG_HUMIDITY 8
#define FLAG_AIR 16
#define FLAG_BOARD_TEMP 32       // board_cC is valid (the PIC's temperature indicator)
#define FLAG_CLOCK_FAULT 64      // taken without the 32.768 kHz crystal: timed by the PIC's own oscillator
#define FLAG_TIME_RESTORED 128   // first reading after the clock was lost and restored from the log
#define FLAG_RESTART_POWER 256   // first reading after the power came back
#define FLAG_RESTART_BROWNOUT 512    // ...after a brown-out reset: the supply sagged (low or loose battery)
#define FLAG_RESTART_WATCHDOG 1024   // ...after the watchdog reset the PIC: the firmware stopped responding
#define FLAG_SKIPPED 2048        // one or more readings before this one could not be stored (FRAM write failed)
#define FLAG_SUPPLY 4096         // supply_mV is valid
#define FLAG_BATTERY_LOW 8192    // the cell had fallen below 3.30 V: the battery is nearly empty
#define FLAG_ODOMETER 16384      // odo_pulses is valid (records from before the odometer have it clear)
// Never stored: added in downloads to a record whose checksum is wrong, so KilnDownload can mark it.
#define FLAG_DAMAGED 32768U
#define FLAG_NOTES (FLAG_TIME_RESTORED | FLAG_RESTART_POWER | FLAG_RESTART_BROWNOUT | FLAG_RESTART_WATCHDOG | \
                    FLAG_SKIPPED | FLAG_CLOCK_FAULT)   // the flags the PC app turns into notes
#ifdef MPLAB_SIM_DEMO
#define LOG_CAPACITY 96UL
#else
#define LOG_CAPACITY 16376UL
#endif    // 512 KB / 32 bytes, less the last 256 bytes for settings

typedef struct {
  uint16_t magic;      // RECORD_MAGIC; erased flash reads 0xFFFF
  uint16_t flags;      // FLAG_* bits: which fields are valid
  uint32_t epoch;      // seconds since 1970
  int16_t rtd1_cC;     // deg C x 100: -327.68 to +327.67 C, far beyond any kiln (warmer reads as out of range)
  int16_t rtd2_cC;
  int16_t spare[3];    // written as 0: with reserved, keeps the record at 32 bytes
  int16_t board_cC;    // temperature of the electronics, deg C x 100
  uint16_t supply_mV;  // the cell (supply) voltage in mV (FLAG_SUPPLY): shows the battery running down
  int16_t odo_pulses;  // measuring-wheel net pulses since the run started, forward minus backward (FLAG_ODOMETER)
  int16_t dp_50ths;    // pitot pressure, Pa x 50, so +/-500 Pa fits
  uint16_t humidity_cPct;  // % x 100
  uint16_t reserved;   // spare, written as 0
  uint16_t crc;        // CRC-16/CCITT-FALSE of the 30 bytes before it (flash_log_crc)
} LogRecord;
typedef char log_record_must_be_32_bytes[sizeof(LogRecord) == 32 ? 1 : -1];

// Kept at the end of the FRAM, so it survives restarts and erasing the log. Two copies are kept (A and B); each
// save overwrites the older one, so a power cut during a save leaves the other copy good.
typedef struct {
  uint32_t date_offset;     // seconds to add to this run's times (counted from power-on) to get the real date;
                            // set by t during the run, 0 until then, cleared by E. First, so it sits on a 4-byte
                            // boundary on the PC as well.
  uint16_t magic;
  int16_t air_zero_50ths;   // pressure offset, Pa x 50
  uint16_t pressure_x100;   // local air pressure, kPa x 100
  uint16_t line_feet;       // no longer used (the old line setting): kept so settings saved by
  uint16_t line_hours;      // earlier firmware still load and pass their checksum
  uint16_t odo_mm_x10;      // measuring wheel: distance per pulse, mm x 10 (750 = 300 mm / 4 magnets = 0.2461 ft)
  uint16_t seq;             // save number: the copy with the higher one is newer
  uint16_t check;
} Settings;
typedef char settings_must_fit_a_32_byte_copy[sizeof(Settings) <= 32 ? 1 : -1];

bool settings_load(Settings *s);    // the newer good copy; false if neither copy is good
bool settings_save(const Settings *s);   // writes the older copy and reads it back; false if it did not store

bool flash_present(void);
void flash_log_begin(void);          // finds the first empty slot
uint32_t flash_log_count(void);
bool flash_log_full(void);
bool flash_log_append(const LogRecord *r);   // fills in the checksum, reads the record back; false if it did not store
// Reads one record. Returns false if its checksum is wrong: the record is damaged and its values must not be used.
bool flash_log_get(uint32_t index, LogRecord *r);
// True if flash_log_begin found a half-written record at the end of the log (the power failed while it was being
// written) and dropped it. That reading is lost; the power cut shows on the next reading as a restart and a gap.
bool flash_log_dropped_torn(void);
uint16_t flash_log_crc(const LogRecord *r);
bool flash_log_erase(void);          // takes a few seconds
bool flash_prepare_if_new(void);     // true if a new chip had to be prepared
void flash_sleep(void);              // hibernate until the next access (which wakes it); the data is kept

#endif
