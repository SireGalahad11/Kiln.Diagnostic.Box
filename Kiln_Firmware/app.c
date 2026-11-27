// Kiln Diagnostic Box data logger - PIC18F27Q43.
//
// What it does
//   Every 30 seconds for 65 hours (7,800 readings) it reads every sensor, works out humidity, air speed
//   and distance from the measuring wheel, prints the reading, and stores it in the FRAM. After the run, KilnDownload.exe on a
//   PC sends D through the PICkit 5 and turns the whole run into one Excel file.
//
// Sensors
//   Ambient (dry bulb)  4-wire PT1000 through MAX31865 #1 (CS RA0)
//   Wet bulb            4-wire PT1000 in a wet wick, through MAX31865 #2 (CS RA1); 4-wire cancels the cable
//                       resistance
//   Humidity            calculated from the dry and wet bulbs
//   Air speed           S-type pitot tube and ND210-SM02-R pressure sensor
//   Odometer            measured: measuring wheel 300 mm round with 4 magnets, two reed switches on RB4 (A) and
//                       RB5 (B) for direction. d = n x 0.2461 ft (75.0 mm per pulse). The net count (forward
//                       minus backward) is stored with every reading and put back after a restart
//   Time                the PIC's Timer1 on a 32.768 kHz crystal (CM7V-T1A on RC0/RC1); no backup battery
//   Electronics temp    the PIC's built-in temperature indicator
//   Storage             MB85RS4MTY FRAM (CS RB0)
//   Battery             one Saft LSH 20-150 (3.6 V, 14 Ah) into J4, straight onto the supply rail (no regulator).
//                       The PIC measures the cell voltage with every reading; it stays near 3.5-3.6 V and only
//                       falls when the cell is nearly empty
//
// Magnet key on/off (soft latch on RA2, order list #5-#7)
//   Swipe the magnet: the latch switches the power on and the box starts.
//     Empty log       a new run starts recording straight away
//     Finished run    nothing new is recorded; the LEDs show the result (green good, red errors) and the box
//                     stays on for 30 min (longer while the serial port is in use) for the download, then switches
//                     itself off. Download with KilnDownload, which erases the box after checking the file.
//   The box switches itself off: at the end of the run (after the result is saved), after a successful erase
//   (ready for the next swipe), and at the end of the download window. A brown-out or watchdog reset
//   restarts with the power still held: the latch holds itself on, and RA2 only switches it off (low = off).
//   Swipe the magnet again while the box is on: it switches off (when the magnet has left the reed). Part-way
//   through a run the readings so far are kept, and the next swipe carries the run on (marked as a restart, with
//   the gap in the times). The swipe that switched it on doesn't count. The reed reaches RA5 through a 1N4148.
//   With no latch fitted (or a bench supply) the power stays on and the box carries on as before: it stays
//   finished at the end of the run, and an erase starts a new run straight away.
//
// PICkit 5 (8-pin header): programs the PIC (pins 1-5: MCLR, VDD, GND, ICSPDAT RB7, ICSPCLK RB6) and carries the
// serial port for KilnDownload and the commands below (pin 7 = PIC TX RC6, pin 8 = PIC RX RC7), shown on the PC
// as a COM port. Swipe the box on before plugging the PICkit in, and tell MPLAB not to power the target.
//
// Low power (matches the team's power budget: PIC asleep between readings, converters powered only to measure,
// FRAM in hibernate)
//   PIC                 sleeps between readings. It wakes every second on the crystal (to keep time and check for
//                       a reading), on any odometer reed change (each change is debounced and counted awake, then
//                       it sleeps again) and on serial input. It stays awake for 60 s after any serial activity.
//                       Without a running crystal it stays awake (nothing would wake it on time).
//   RTD converters      bias off and idle between readings; one conversion per reading (about 80 ms)
//   FRAM                hibernates between uses; the stored data is kept (FRAM needs no power to hold it)
//   LEDs                show the status for 10 min after power-up or a new run, for 2 min after a serial command,
//                       and at the end of the run; off the rest of the time
//
// If something fails
//   A sensor fails      its values are blank; everything else carries on; Excel marks where it stopped and restarted
//   Power cut           on restart the run carries on; the next reading is marked with why the PIC restarted.
//                       The clock restarts from the last stored reading, so later times are late by the cut
//   Battery low         the cell below 3.30 V: a warning on the serial port and in s, stored with the
//                       reading. Recording carries on; it is not counted as an error
//   Brown-out           the PIC resets cleanly below 2.85 V instead of running on a sagging supply
//   Firmware stuck      the watchdog resets the PIC after about 4 s
//   FRAM write fails    tried 3 times, then that reading is skipped and recording carries on
//   Overheating         the electronics temperature is stored with every reading
//   Clock drift         readings are timed by the crystal (+/-20 ppm, about 150 ppm at 85 C), not the PIC's
//                       oscillator (1-2 %)
//
// Serial commands, 115200 baud, end each with Enter
//   s                        status
//   d                        print the stored readings as text
//   D                        download format used by KilnDownload.exe
//   t 2026-11-05 08:00:00    give the run its real date and time; works any time during the run, once
//   E                        erase the log and start a new run: asks first, and only ERASE typed within 30 s
//                            erases, so one stray key can never wipe a run
//   X count checksum         sent by KilnDownload after it has checked and saved a download: erases only if both
//                            numbers match the last D and nothing new has been stored since (no typing needed)
//   The first character sent to a sleeping box wakes it and is lost; KilnDownload sends a spare line first.
//
// Recording starts as soon as the box is powered on with an empty log: no laptop is needed at the kiln. Until t is
// sent, times count from power-on (Excel shows hours since the start). A run lasts 65 hours from power-on (or an erase).
//   z                        zero the air speed sensor, with the fan off
//   p 101.3                  local air pressure in kPa
//   o 75                     the measuring wheel moves 75.0 mm (0.2461 ft) per pulse
//
// LEDs (green D1 on RC5, red D2 on RC2)
//   (Shown for 10 min after power-up or a new run, 2 min after a serial command, and at the end of the run.)
//   Green on                 powered, and every part worked at the last reading
//   Green and red flashing   something is failing right now and needs fixing (before or during the run); the
//                            run carries on
//   After the 65 hours:
//     green on, red off      every reading of the run was good
//     green off, red on      something failed during the run (a sensor, the FRAM, the clock crystal not
//                            running, the electronics over 85 C, a brown-out or a watchdog reset). Download
//                            to see where.
//   The result is worked out from the stored log, so it survives a power cut. Erasing starts a new run and clears it.
#include "app.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "flash_log.h"
#include "hal.h"
#include "sensors.h"

#define READING_MS   30000UL
#define READING_S    (READING_MS / 1000UL)
#define RUN_SECONDS  (65UL * 3600UL)
#define RUN_READINGS (RUN_SECONDS / READING_S)   // 7,800
#define EPOCH_2000   946684800UL
#define EPOCH_2001   978307200UL   // earlier times are counted from power-on, not real dates
#define CLOCK_POLL_MS 200     // how often the clock is checked while waiting for a reading
#define BOARD_HOT_CC 8500     // 85 C (185 F): the rated limit of the electronics
#define FRAM_TRIES   3        // attempts to store a reading before it is skipped
// There is no regulator: the LSH 20 cell is the supply rail. A lithium-thionyl chloride cell sits flat at about
// 3.5-3.6 V under this load for most of its life, then drops off quickly at the end. Below 3.30 V it has left
// that flat part. The MAX31865s need 3.0 V; the ND210-SM02-R requires a compatible regulated supply; the brown-out reset follows at 2.85 V.
#define SUPPLY_LOW_MV  3300
#define SUPPLY_OK_MV   3350   // back above this before the warning clears, so it does not flicker
#define SUPPLY_HIGH_MV 3600   // the MAX31865's highest rated supply; a fresh cell can sit just above it
#define ODO_DEFAULT_MM_X10 750   // 300 mm round / 4 magnets = 75.0 mm = 0.2461 ft per pulse (d = n x 0.2461 ft)
#define ODO_OLD_DEFAULT_MM_X10 762   // 0.25 ft, the rounded value saved by firmware before 2026-11-24

enum { WAITING, RECORDING, FINISHED };

static const char TEXT_HEADER[] =
    "time,ambient_c,wet_c,humidity_pct,air_mps,dp_pa,board_c,odometer_m";

static bool have_fram, have_clock, reading_due;
static uint8_t state;
static uint32_t last_reading_ms, run_start, run_end;
static uint32_t next_due;     // clock time of the next reading
static uint32_t last_poll_ms;
static bool soft_clock, board_hot;
static bool battery_low;      // the rail is below SUPPLY_LOW_MV (cleared above SUPPLY_OK_MV)
static uint16_t pending_flags;   // notes for the next stored reading: restart cause, clock restored, skipped readings
static uint32_t soft_base;    // time at hal_millis() = 0, when the crystal is not running
static uint32_t good_epoch, good_ms;   // the last time the crystal clock was read, and hal_millis() then
static bool have_good_time;
static uint16_t last_humidity;   // last good humidity, % x 100, for air density...
static int32_t last_humidity_cC; // ...and the dry-bulb temperature it was measured at
static bool working;     // every part worked at the last reading
static bool resumed;     // this power-up carried on with a run already in the log (a power cut, or a log not erased)
static bool run_error;   // something failed at some point in this run
static bool fault_saved; // run_error is confirmed in the PIC's EEPROM
static uint32_t last_fault_try_ms;
// The last download (D) since power-up: KilnDownload sends back its count and checksum with X to erase the box
// once it has checked and saved the file.
static bool last_dl_valid;
static uint32_t last_dl_count;
static uint16_t last_dl_sum;
// Low power: the LEDs show the status only while someone can see them (LED_SHOW_MS after power-up or a new run,
// LED_AFTER_CMD_MS after a serial command, and at the end of the run); the rest of the time they are off.
#define LED_SHOW_MS      600000UL   // 10 min: long enough to check the box while it is closed up and loaded
#define LED_AFTER_CMD_MS 120000UL
static uint32_t leds_from_ms, leds_for_ms;
// Magnet key: after a magnet power-up with a finished run the box waits DOWNLOAD_WINDOW_MS for the download,
// counted from power-up or the last serial command, then switches itself off.
#define DOWNLOAD_WINDOW_MS 1800000UL   // 30 min
static bool download_window;
static uint32_t window_from_ms;
static Settings cfg;
static char line[40];

// A reading is good when every sensor answered, nothing was skipped, the PIC did not reset because of a fault,
// and the electronics were below their limit. A plain power cut is not counted: the run carries on after it.
#define FLAG_PARTS (FLAG_RTD1 | FLAG_RTD2 | FLAG_AIR | FLAG_BOARD_TEMP)
#define FLAG_PROBLEMS (FLAG_RESTART_BROWNOUT | FLAG_RESTART_WATCHDOG | FLAG_SKIPPED | FLAG_CLOCK_FAULT)
static bool reading_ok(const LogRecord *r) {
  return (r->flags & FLAG_PARTS) == FLAG_PARTS && !(r->flags & FLAG_PROBLEMS) && r->board_cC < BOARD_HOT_CC;
}
static uint8_t line_len;

// ---------------------------------------------------------------- output
static uint16_t out_sum;   // running checksum used by the download format

static void out(char c) {
  out_sum = (uint16_t)(out_sum + (uint8_t)c);
  hal_putc(c);
}
static void text(const char *s) {
  while (*s) out(*s++);
}
static void newline(void) {
  hal_putc('\r');
  hal_putc('\n');
}
static void say(const char *s) {
  text(s);
  newline();
}
static void number_u32(uint32_t u) {
  char d[10];
  uint8_t n = 0;
  do {
    d[n++] = (char)('0' + u % 10);
    u /= 10;
  } while (u);
  while (n) out(d[--n]);
}
// The magnitude of a negative number, without negating INT32_MIN
static uint32_t magnitude(int32_t v) { return v < 0 ? (uint32_t)(-(v + 1)) + 1UL : (uint32_t)v; }
static void number(int32_t v) {
  if (v < 0) out('-');
  number_u32(magnitude(v));
}
static void padded(uint16_t v, uint8_t digits) {
  uint16_t limit = 1;
  for (uint8_t i = 1; i < digits; i++) limit *= 10;
  for (; limit > 1 && v < limit; limit /= 10) out('0');
  number(v);
}
// 12345 with 2 decimals prints 123.45
static void decimal(int32_t v, uint8_t decimals) {
  uint32_t scale = 1, u;
  for (uint8_t i = 0; i < decimals; i++) scale *= 10;
  if (v < 0) out('-');
  u = magnitude(v);
  number_u32(u / scale);
  out('.');
  padded((uint16_t)(u % scale), decimals);
}
// A real date prints as 2026-11-05 08:00:00. A time with no date yet (counted from power-on, stored as
// 2000-01-01 plus the time since) prints as hours:minutes:seconds since power-on, such as 20:15:30 or 64:59:30,
// the same way KilnDownload shows it in Excel.
static void date_time(uint32_t epoch) {
  DateTime t;
  if (epoch < EPOCH_2001) {
    uint32_t s = epoch > EPOCH_2000 ? epoch - EPOCH_2000 : 0;
    padded((uint16_t)(s / 3600UL), 2);   // under a year, so the hours fit in 16 bits
    out(':');
    padded((uint16_t)((s / 60UL) % 60UL), 2);
    out(':');
    padded((uint16_t)(s % 60UL), 2);
    return;
  }
  epoch_to_date(epoch, &t);
  padded(t.year, 4);
  out('-');
  padded(t.month, 2);
  out('-');
  padded(t.day, 2);
  out(' ');
  padded(t.hour, 2);
  out(':');
  padded(t.minute, 2);
  out(':');
  padded(t.second, 2);
}

// ---------------------------------------------------------------- time
// A run started before t has times counted from 2000-01-01 at power-on. Once t has given the date, the saved offset
// turns them into real dates wherever a time is shown or downloaded. Real dates (2001 or later) are unchanged.
static uint32_t shown(uint32_t epoch) {
  return (epoch < EPOCH_2001 && cfg.date_offset) ? epoch + cfg.date_offset : epoch;
}

static uint32_t now(void) {
  uint32_t epoch;
  if (soft_clock) return soft_base + hal_millis() / 1000UL;
  if (have_clock && clock_read(&epoch)) {
    good_epoch = epoch;
    good_ms = hal_millis();
    have_good_time = true;
    return epoch;
  }
  // The crystal stopped part-way through: carry on from the last good time on the PIC's own oscillator.
  if (have_good_time) {
    soft_clock = true;
    soft_base = good_epoch - good_ms / 1000UL;
    pending_flags |= FLAG_TIME_RESTORED;
    say("Clock crystal stopped: timing carries on from the PIC's own oscillator (1-2 %)");
    return soft_base + hal_millis() / 1000UL;
  }
  return EPOCH_2000 + hal_millis() / 1000UL;
}

// The clock has no backup battery, so every restart (power cut, brown-out, watchdog) loses the time, and a
// missing crystal never had it: carry on from the last stored reading. Later times are late by the length of
// the power cut, and the timestamps show no gap; the first reading after it is marked FLAG_TIME_RESTORED.
static void restore_time(uint32_t epoch) {
  DateTime t;
  epoch_to_date(epoch, &t);
  soft_clock = !(have_clock && clock_write(&t) && clock_is_set());
  if (soft_clock) soft_base = epoch - hal_millis() / 1000UL;
  pending_flags |= FLAG_TIME_RESTORED;
  say("The PIC restarted and its clock has no backup battery: restarted from the last stored time.");
  say("Times from here are late by however long the power was off.");
}

// Readings are timed by the crystal, not the PIC's internal oscillator, which can drift 1-2 % (more when hot)
// and would end the 7,800 readings early or late. Without a running crystal, the PIC's timer is used.
static bool reading_is_due(void) {
  uint32_t t;
  if (reading_due) return true;
  if (have_clock && !soft_clock && state != WAITING) {
    if (hal_millis() - last_poll_ms < CLOCK_POLL_MS) return false;
    last_poll_ms = hal_millis();
    if (clock_read(&t)) return t >= next_due;
  }
  return hal_millis() - last_reading_ms >= READING_MS;
}

// ---------------------------------------------------------------- values worked out from a stored reading
typedef struct {
  bool dry, wet, humidity, air, board, odo;
  int32_t dry_cC, wet_cC, humidity_cPct, air_cms, dp_cPa, board_cC, odo_cm;
} Values;

// Odometer net pulses to cm, rounded to the nearest cm both ways: +/-32,767 pulses x 10000 fits in 32 bits.
// Negative when the line has carried the box back past where the run started.
static int32_t odo_cm(int16_t pulses) {
  int32_t mm_x10 = (int32_t)pulses * cfg.odo_mm_x10;
  return mm_x10 >= 0 ? (mm_x10 + 50) / 100 : -((-mm_x10 + 50) / 100);
}

static void work_out(const LogRecord *r, Values *v) {
  memset(v, 0, sizeof(*v));
  v->dry = (r->flags & FLAG_RTD1) != 0;
  v->wet = (r->flags & FLAG_RTD2) != 0;
  v->humidity = (r->flags & FLAG_HUMIDITY) != 0;
  v->air = (r->flags & FLAG_AIR) != 0;
  v->board = (r->flags & FLAG_BOARD_TEMP) != 0;
  v->board_cC = r->board_cC;
  v->dry_cC = r->rtd1_cC;
  v->wet_cC = r->rtd2_cC;
  v->humidity_cPct = r->humidity_cPct;
  v->dp_cPa = (int32_t)r->dp_50ths * 2;
  if (v->air && v->dry) v->air_cms = air_speed_cms(v->dp_cPa, v->dry_cC, r->humidity_cPct);
  v->odo = (r->flags & FLAG_ODOMETER) != 0;   // measured by the wheel
  v->odo_cm = odo_cm(r->odo_pulses);
}

static void field(bool valid, int32_t value, uint8_t decimals) {
  out(',');
  if (valid) decimal(value, decimals);
}

// One reading as readable text, the same columns as TEXT_HEADER.
static void print_reading(const LogRecord *r) {
  Values v;
  work_out(r, &v);
  date_time(shown(r->epoch));
  field(v.dry, v.dry_cC, 2);
  field(v.wet, v.wet_cC, 2);
  field(v.humidity, v.humidity_cPct, 2);
  field(v.air && v.dry, v.air_cms, 2);
  field(v.air, v.dp_cPa, 2);
  field(v.board, v.board_cC, 2);
  field(v.odo, v.odo_cm, 2);
  newline();
}

// ---------------------------------------------------------------- the error marker in the PIC's EEPROM
// Reads the marker at start-up. A half-written or cut-short marker counts as an error, but is not yet confirmed,
// so save_fault() writes it again.
static void read_fault_marker(void) {
  uint8_t f = hal_fault_read();
  run_error = f != FAULT_NONE;
  fault_saved = f == FAULT_SET;
  if (f == FAULT_UNSURE) say("EEPROM error marker was cut short by a reset: counted as an error");
}

// Writes the marker until it reads back confirmed. Called after each reading and, after the run, every 30 s.
static void save_fault(void) {
  if (!run_error || fault_saved) return;
  last_fault_try_ms = hal_millis();
  fault_saved = hal_mark_fault(true);
  if (!fault_saved) say("EEPROM error marker did not store: trying again in 30 s");
}

// ---------------------------------------------------------------- the battery
static void say_volts(uint16_t mv) {
  decimal(mv / 10, 2);   // 3304 mV prints 3.30
  text(" V");
}

// Measures the rail and updates battery_low. Says so once when it goes low, and once when it recovers.
static bool check_supply(uint16_t *mv) {
  if (!hal_supply_mv(mv)) return false;
  bool was_low = battery_low;
  battery_low = *mv < SUPPLY_LOW_MV || (battery_low && *mv < SUPPLY_OK_MV);
  if (battery_low && !was_low) {
    text("Battery low: supply ");
    say_volts(*mv);
    say(". Fit a new Saft LSH 20-150 before the next run");
  } else if (was_low && !battery_low) {
    text("Supply back to ");
    say_volts(*mv);
    newline();
  }
  return true;
}

// ---------------------------------------------------------------- taking a reading
static void report_rtd_fault(uint8_t channel, uint8_t fault) {
  text(channel ? "Wet bulb " : "Dry bulb ");
  if (fault == RTD_FAULT_RANGE) {
    say("out of range: check for a short");
  } else {
    text("fault ");
    number(fault);
    newline();
  }
}

static void take_reading(void) {
  LogRecord r;
  int32_t pressure, centi_c;
  uint8_t fault;
  memset(&r, 0, sizeof(r));
  r.magic = RECORD_MAGIC;
  r.epoch = now();

  // The record keeps each temperature in 16 bits (deg C x 100, up to 327.67 C); anything hotter is out of range.
  // Low power: the converters measure once now (bias on for about 80 ms) and go back to idle straight after.
  rtd_measure();
  fault = rtd_read(0, &centi_c);
  if (!fault && (centi_c > 32767 || centi_c < -32768)) fault = RTD_FAULT_RANGE;
  if (fault) report_rtd_fault(0, fault);
  else {
    r.rtd1_cC = (int16_t)centi_c;
    r.flags |= FLAG_RTD1;
  }
  fault = rtd_read(1, &centi_c);
  if (!fault && (centi_c > 32767 || centi_c < -32768)) fault = RTD_FAULT_RANGE;
  rtd_idle();
  if (fault) report_rtd_fault(1, fault);
  else {
    r.rtd2_cC = (int16_t)centi_c;
    r.flags |= FLAG_RTD2;
  }

  // Humidity from the dry and wet bulbs. The wick is taken to be always wet, so a wet bulb equal to the dry bulb
  // means saturated air (100 %).
  if ((r.flags & FLAG_RTD1) && (r.flags & FLAG_RTD2) &&
      humidity_from_bulbs(r.rtd1_cC, r.rtd2_cC, &r.humidity_cPct)) {
    r.flags |= FLAG_HUMIDITY;
    last_humidity = r.humidity_cPct;
    last_humidity_cC = r.rtd1_cC;
  }
  // Air speed needs the air density, which depends on humidity. If the wet bulb has failed, assume the air still
  // holds as much water as at the last good reading, and work out what humidity that is at today's temperature.
  if (!(r.flags & FLAG_HUMIDITY)) {
    if ((r.flags & FLAG_RTD1) && last_humidity)
      r.humidity_cPct = humidity_at(last_humidity_cC, last_humidity, r.rtd1_cC);
    else
      r.humidity_cPct = last_humidity;
  }
  if (airflow_read(&pressure)) {
    r.dp_50ths = (int16_t)(pressure / 2 - cfg.air_zero_50ths);
    r.flags |= FLAG_AIR;
  }
  // The measuring wheel: net pulses, so a line that backs up takes distance off. A stuck or unplugged sensor
  // still reads as a count, so the firmware cannot tell it has failed; KilnDownload marks where the count stops
  // changing while the line should be moving, and where it goes backward.
  r.odo_pulses = hal_odo_count();
  r.flags |= FLAG_ODOMETER;

  // Temperature of the electronics, so overheating shows in the data
  if (board_temperature(&r.board_cC)) {
    r.flags |= FLAG_BOARD_TEMP;
    if (!board_hot && r.board_cC >= BOARD_HOT_CC) say("Electronics above 85 C (185 F): over their rated limit");
    if (board_hot && r.board_cC < BOARD_HOT_CC - 200) say("Electronics back below 85 C");
    board_hot = r.board_cC >= BOARD_HOT_CC || (board_hot && r.board_cC >= BOARD_HOT_CC - 200);
  }

  // The cell voltage, so the download shows the battery running down. A low battery is a warning, not an error.
  if (check_supply(&r.supply_mV)) {
    r.flags |= FLAG_SUPPLY;
    if (battery_low) r.flags |= FLAG_BATTERY_LOW;
  }

  // Every reading taken without the crystal is marked, so a dead crystal still shows after a restart
  if (soft_clock || !have_clock) r.flags |= FLAG_CLOCK_FAULT;
  r.flags |= pending_flags;

  print_reading(&r);
  bool stored = false;
  if (state == RECORDING && have_fram) {
    if (flash_log_full()) {
      say("The log is full: download it, then erase it (E, then ERASE)");
    } else {
      // A failed write is tried again; if it still fails the reading is skipped and recording carries on.
      // The next stored reading is marked, so the gap is explained in Excel.
      for (uint8_t i = 0; i < FRAM_TRIES && !stored; i++) stored = flash_log_append(&r);
      if (stored) {
        pending_flags = 0;   // the notes are on a stored reading now
      } else {
        pending_flags |= FLAG_SKIPPED;
        say("FRAM write failed: this reading was not stored. Recording carries on");
      }
    }
  }
  working = reading_ok(&r) && have_fram && (stored || state != RECORDING);
  if (state == RECORDING && !working) run_error = true;
  // Also in the PIC's EEPROM straight away: if this reading could not be stored and the power goes off before
  // the next one is, the FRAM log would not show it.
  if (state == RECORDING) save_fault();
}

// Until the run is finished: green steady = all good; green and red flashing together = something is failing now
// and needs fixing. After the 65 hours: green = the whole run was good, red = there were errors.
static void show_leds(void) {
  bool blink = (hal_millis() / 500UL) & 1;
  if (state == FINISHED) hal_leds(!run_error, run_error);
  else if (hal_millis() - leds_from_ms >= leds_for_ms) hal_leds(false, false);   // nobody can see them: save power
  else if (working) hal_leds(true, false);
  else hal_leds(blink, blink);
}

// A new run starts with no error.
static void clear_fault(void) {
  run_error = fault_saved = false;
  if (!hal_mark_fault(false)) say("EEPROM fault marker could not be cleared: a restart may show red wrongly");
}

// After a restart part-way through (or after) a run, the RAM is gone: look through the stored readings again.
static void check_log_for_errors(void) {
  LogRecord r;
  uint32_t count = flash_log_count();
  // run_error already holds the EEPROM marker, read in app_setup
  for (uint32_t i = 0; i < count && !run_error; i++) {
    if (!flash_log_get(i, &r) || !reading_ok(&r)) run_error = true;   // a damaged record counts as an error
    if ((i & 63) == 0) app_idle();
  }
}

// ---------------------------------------------------------------- the 65-hour run
// Switches the box off through the magnet key's latch. Returns only if the power is still on (no latch fitted,
// a bench supply, or the magnet still on the reed); the caller then carries on as the box did before the latch.
static void power_off(const char *why) {
  text("Switching off: ");
  say(why);
  if (have_fram) flash_sleep();
  hal_power_off();
  say("Still powered (no magnet-key latch, or the magnet is on the reed): carrying on");
}

static void check_finished(void) {
  if (state != RECORDING) return;
  if ((have_fram && flash_log_count() >= RUN_READINGS) || now() >= run_end) {
    state = FINISHED;
    text("Run complete: ");
    number((int32_t)flash_log_count());
    say(" readings. Run KilnDownload on the PC to get the Excel file");
    say(run_error ? "LED: RED - there were errors during the run, see the download"
                  : "LED: GREEN - every reading of the run was good");
  }
}

// The run has just finished: make sure the result is stored, show it on the LEDs for a few seconds, then switch off.
// Swiping the magnet at the bench switches it back on with the result showing, ready for the download.
#define RESULT_SHOW_MS 5000UL
static void end_of_run(void) {
  if (run_error && !fault_saved) save_fault();
  show_leds();
  uint32_t from = hal_millis();
  while (hal_millis() - from < RESULT_SHOW_MS) {
    hal_kick();
    hal_delay_ms(10);
  }
  power_off("run complete, the result is stored (swipe the magnet to download)");
}

// Works out the state from what is stored, so a power cut changes nothing.
// The first and the last records whose checksums are good. A damaged one is skipped over; if none is good, the
// log's own count still says a run is under way, so the times start again from now.
static bool good_record(bool from_end, LogRecord *r) {
  uint32_t count = flash_log_count();
  for (uint32_t n = 0; n < count; n++) {
    if (flash_log_get(from_end ? count - 1 - n : n, r)) return true;
    if ((n & 63) == 0) app_idle();
  }
  memset(r, 0, sizeof(*r));
  r->epoch = now();
  return false;
}

static void start_or_resume(void) {
  LogRecord first, last;
  leds_from_ms = hal_millis();   // a run is starting or carrying on: show the LEDs while the box is loaded
  leds_for_ms = LED_SHOW_MS;
  if (have_fram && flash_log_count() > 0) {
    good_record(false, &first);
    good_record(true, &last);
    // Restarting part-way through a run: note why, on the next stored reading
    switch (hal_reset_cause()) {
      case RESET_BROWN_OUT:
        pending_flags |= FLAG_RESTART_BROWNOUT;
        say("Restarted after a brown-out (low supply)");
        break;
      case RESET_WATCHDOG:
        pending_flags |= FLAG_RESTART_WATCHDOG;
        say("Restarted by the watchdog");
        break;
      default:
        pending_flags |= FLAG_RESTART_POWER;
        break;
    }
    if (now() <= last.epoch) restore_time(last.epoch + READING_S);
    last_humidity = last.humidity_cPct;
    last_humidity_cC = last.rtd1_cC;
    // The pulse count was in RAM: carry on from the last stored reading. Pulses while the power was off are lost.
    hal_odo_set((last.flags & FLAG_ODOMETER) ? last.odo_pulses : 0);
    run_start = first.epoch;
    run_end = run_start + RUN_SECONDS;
    next_due = last.epoch + READING_S;   // straight away if that time has passed
    check_log_for_errors();   // a brown-out or watchdog reset is caught when the next reading is stored, marked
    working = reading_ok(&last);
    state = RECORDING;
    resumed = true;
    check_finished();
    // The box cannot tell a power cut from a new trip (the clock is lost either way), so say plainly what it is
    // doing: a log left over from the last trip must be downloaded and erased, or the new trip is not recorded
    // properly.
    if (state == FINISHED) {
      say("The stored run is complete, so NOTHING NEW IS BEING RECORDED.");
      say("For a new trip: download it (KilnDownload), then erase it (E, then ERASE).");
      say("The box switches itself off after 30 min with no download.");
      download_window = true;
      window_from_ms = hal_millis();
    } else {
      text("Carrying on with the stored run (");
      number((int32_t)flash_log_count());
      say(" readings). If this is a NEW trip, download and erase it first (E, then ERASE),");
      say("or the new trip is added to the old run.");
    }
  } else {
    resumed = false;
    // An empty log: a new run starts straight away, so nothing is lost if nobody sends t before the box goes into
    // the kiln. Until t gives the date, times count from 2000-01-01 at power-on (shown as hours:minutes:seconds).
    // An empty log is not proof of a new run (a dead FRAM also reads as empty), so the EEPROM error marker is left
    // alone here; only a successful erase clears it.
    if (!clock_is_set()) say("Recording started. Times count from power-on until t gives the date and time");
    run_start = now();
    run_end = run_start + RUN_SECONDS;
    state = RECORDING;
    hal_odo_set(0);   // the odometer counts from the start of the run
    next_due = 0;   // a new schedule from the first reading
    reading_due = true;
  }
}

// ---------------------------------------------------------------- downloads
static void print_log(void) {
  LogRecord r;
  uint32_t count = have_fram ? flash_log_count() : 0;
  say(TEXT_HEADER);
  for (uint32_t i = 0; i < count; i++) {
    if (flash_log_get(i, &r)) {
      print_reading(&r);
    } else {
      text("# reading ");
      number((int32_t)i + 1);
      say(" damaged (checksum wrong): left out");
    }
  }
  text("# readings: ");
  number((int32_t)count);
  newline();
}

// Download format for KilnDownload.exe: whole numbers only, a blank field for a missing value,
// then a count and checksum so a damaged download is caught.
static void field_raw(bool valid, int32_t value) {
  out(',');
  if (valid) number(value);
}

static void download(void) {
  LogRecord r;
  Values v;
  uint32_t count = have_fram ? flash_log_count() : 0;
  uint32_t last_epoch = 0;   // the last good record's time, to place a damaged one in the timeline
  say("#KILN-DATA,6");
  text("#settings,");
  number(cfg.pressure_x100);
  out(',');
  number(cfg.odo_mm_x10);
  newline();
  say("#columns,epoch,ambient_cC,wet_cC,humidity_cPct,air_cms,dp_cPa,board_cC,"
      "odometer_cm,notes");
  // Damaged records at the very start are timed back from the first good one
  uint32_t lead = 0;
  while (lead < count && !flash_log_get(lead, &r)) lead++;
  if (lead < count) last_epoch = shown(r.epoch) - READING_S * (lead + 1);
  out_sum = 0;
  for (uint32_t i = 0; i < count; i++) {
    if (!flash_log_get(i, &r)) {
      // A damaged record: none of its values can be trusted. It still gets a row, 30 s after the reading before,
      // with every value blank and the FLAG_DAMAGED note, so the row count matches and Excel shows where it was.
      last_epoch += READING_S;
      number_u32(last_epoch);
      for (uint8_t k = 0; k < 7; k++) out(',');   // the 7 values, all blank
      out(',');
      number_u32(FLAG_DAMAGED);
      newline();
      if ((i & 63) == 0) app_idle();
      continue;
    }
    last_epoch = shown(r.epoch);
    work_out(&r, &v);
    number_u32(shown(r.epoch));   // unsigned: dates after January 2038 stay positive
    field_raw(v.dry, v.dry_cC);
    field_raw(v.wet, v.wet_cC);
    field_raw(v.humidity, v.humidity_cPct);
    field_raw(v.air && v.dry, v.air_cms);
    field_raw(v.air, v.dp_cPa);
    field_raw(v.board, v.board_cC);
    field_raw(v.odo, v.odo_cm);
    out(',');
    number(r.flags & FLAG_NOTES);
    newline();
    if ((i & 63) == 0) app_idle();
  }
  uint16_t sum = out_sum;
  last_dl_valid = true;
  last_dl_count = count;
  last_dl_sum = sum;
  text("#end,");
  number((int32_t)count);
  out(',');
  number(sum);
  newline();
}

// ---------------------------------------------------------------- commands
static bool digits(const char **p, uint8_t n, char after, uint16_t *value) {
  uint16_t v = 0;
  for (uint8_t i = 0; i < n; i++) {
    char c = *(*p)++;
    if (c < '0' || c > '9') return false;
    v = (uint16_t)(v * 10 + (uint16_t)(c - '0'));
  }
  if (*(*p)++ != after) return false;
  *value = v;
  return true;
}

// A number up to 100000 with up to one decimal place, returned x 10. The limit is checked before each digit is
// added, in unsigned arithmetic, so no input length can overflow.
static bool tenths(const char *s, int32_t *value) {
  uint32_t whole = 0;
  bool any = false;
  for (; *s >= '0' && *s <= '9'; s++) {
    uint32_t digit = (uint32_t)(*s - '0');
    if (whole > (100000UL - digit) / 10UL) return false;
    whole = whole * 10UL + digit;
    any = true;
  }
  if (!any) return false;
  uint32_t result = whole * 10UL;
  if (*s == '.') {
    if (s[1] < '0' || s[1] > '9') return false;
    result += (uint32_t)(s[1] - '0');
    s += 2;
  }
  if (*s) return false;
  *value = (int32_t)result;
  return true;
}

static void save_settings(void) {
  if (!have_fram) say("No FRAM: this setting is lost at the next restart");
  else if (!settings_save(&cfg)) say("Settings did not store in the FRAM: send the command again");
}

static void set_clock(const char *s) {
  uint16_t y, mo, d, h, mi, se;
  DateTime t;
  if (!digits(&s, 4, '-', &y) || !digits(&s, 2, '-', &mo) || !digits(&s, 2, ' ', &d) || !digits(&s, 2, ':', &h) ||
      !digits(&s, 2, ':', &mi) || !digits(&s, 2, 0, &se)) {
    say("Use: t 2026-11-05 08:00:00");
    return;
  }
  t.year = y;
  t.month = (uint8_t)mo;
  t.day = (uint8_t)d;
  t.hour = (uint8_t)h;
  t.minute = (uint8_t)mi;
  t.second = (uint8_t)se;
  if (!date_is_valid(&t)) {
    say("That date or time does not exist");
  } else if (t.year < 2020) {
    // Times before 2001 are kept for runs with no crystal (counted from 2000-01-01), and KilnDownload shows those as
    // hours since the start. A real date must never look like that.
    say("Use the real date (2020 or later)");
  } else if (have_fram && flash_log_count() > 0) {
    // A run is already recording, counted from power-on. Its times are not changed in the FRAM; the offset to the
    // real date is saved instead and added whenever a time is printed or downloaded, so every reading of the run,
    // even the ones before t, gets its real date. A run can only be given its date once.
    LogRecord first;
    good_record(false, &first);
    if (first.epoch >= EPOCH_2001 || cfg.date_offset) {
      say("This run already has its date. To start a new run: download it, then erase it (E, then ERASE)");
      return;
    }
    cfg.date_offset = date_to_epoch(&t) - now();
    save_settings();
    text("Date set for this run: now ");
    date_time(shown(now()));
    newline();
    say("Every reading of the run, including the ones before t, gets the real date and time");
  } else if (!have_clock || !clock_write(&t)) {
    say("Clock crystal NOT RUNNING");
  } else {
    soft_clock = false;
    text("Clock set: ");
    date_time(now());
    newline();
    start_or_resume();
  }
}

static void zero_air(void) {
  int32_t pressure;
  if (!airflow_read(&pressure)) {
    say("Air speed sensor NOT FOUND");
  } else if (pressure > 500 || pressure < -500) {
    say("Too much pressure to zero: turn the fan off first");
  } else {
    cfg.air_zero_50ths = (int16_t)(pressure / 2);
    save_settings();
    text("Air speed sensor zeroed, offset ");
    decimal(pressure, 2);
    say(" Pa");
  }
}

static void set_pressure(const char *s) {
  int32_t v;
  if (!tenths(s, &v) || v < 500 || v > 1100) {
    say("Use: p 101.3 (kPa, from 50 to 110)");
    return;
  }
  cfg.pressure_x100 = (uint16_t)(v * 10);
  sensors_set_pressure((float)cfg.pressure_x100 / 100.0f);
  save_settings();
  text("Air pressure set: ");
  decimal(cfg.pressure_x100, 2);
  say(" kPa");
}

// o 75: the measuring wheel's distance per pulse in mm (wheel circumference / number of magnets). Stored readings
// keep their pulse count, so changing this changes the distances in the next download too.
static void set_wheel(const char *s) {
  int32_t v;
  if (!tenths(s, &v) || v < 10 || v > 10000) {
    say("Use: o 75 (mm per pulse, from 1 to 1000; 300 mm wheel / 4 magnets = 75)");
    return;
  }
  cfg.odo_mm_x10 = (uint16_t)v;
  save_settings();
  text("Odometer set: ");
  decimal(cfg.odo_mm_x10, 1);
  say(" mm per pulse");
}

// cm to feet x 100, rounded to the nearest both ways
static int32_t hundredths_ft(int32_t cm) {
  float f = (float)cm / 0.3048f;
  return (int32_t)(f >= 0.0f ? f + 0.5f : f - 0.5f);   // no overflow
}

static void status(void) {
  int32_t pressure;
  text("Time: ");
  date_time(shown(now()));
  if (!have_clock) text("  (crystal not running)");
  if (now() < EPOCH_2001 && !cfg.date_offset) text("  (counted from power-on: send t for the real date)");
  newline();
  text("Clock crystal: ");
  say(have_clock ? "OK" : "NOT RUNNING");
  text("FRAM: ");
  say(have_fram ? "OK" : "NOT FOUND");
  text("Air speed sensor: ");
  say(airflow_read(&pressure) ? "OK" : "NOT FOUND");
  int16_t board;
  if (board_temperature(&board)) {
    text("Electronics: ");
    decimal(board, 2);
    say(" C");
  }
  uint16_t mv;
  text("Battery: ");
  if (!check_supply(&mv)) {
    say("could not be measured");
  } else {
    say_volts(mv);
    if (battery_low) say("  LOW - fit a new Saft LSH 20-150");
    else if (mv > SUPPLY_HIGH_MV) say("  (good, but above the MAX31865's 3.6 V rating)");
    else say("  (good)");
  }
  text("Readings stored: ");
  number((int32_t)flash_log_count());
  text(" of ");
  number((int32_t)RUN_READINGS);
  newline();
  if (resumed && state != FINISHED)
    say("  Carried on from before the last power-up. If this is a new trip: download, then E and ERASE");
  text("Air pressure: ");
  decimal(cfg.pressure_x100, 2);
  say(" kPa");
  int16_t pulses = hal_odo_count();
  text("Odometer: ");
  number(pulses);
  text(" net pulses = ");
  decimal(hundredths_ft(odo_cm(pulses)), 2);
  text(" ft (");
  decimal(cfg.odo_mm_x10, 1);
  say(" mm per pulse)");
  text("LEDs: ");
  if (state == FINISHED) say(run_error ? "red (errors during the run)" : "green (run good)");
  else {
    text(working ? "green (working)" : "green and red flashing (something is failing now)");
    say(run_error ? "; this run has had an error, so red at the end" : "; no errors so far");
  }
  text("Run: ");
  if (state == FINISHED) {
    say("complete, nothing new is recorded. Download it, then erase it (E, then ERASE) before the next trip");
  } else {
    text("recording until ");
    date_time(shown(run_end));
    newline();
  }
}

// ok_reply (or NULL) is sent once the erase has worked, before the box switches itself off.
static bool erase(const char *ok_reply) {
  bool done = false;
  if (!flash_present()) {
    have_fram = false;
    say("No FRAM found: nothing erased");
    return false;
  }
  say("Erasing the log...");
  have_fram = true;
  pending_flags = 0;
  board_hot = false;
  last_humidity = 0;
  if (flash_log_erase()) {
    say("Done");
    done = true;
    clear_fault();   // the only place the error marker is cleared: the user started a new run on purpose
    if (cfg.date_offset) {   // the old run's date does not belong to the new one
      cfg.date_offset = 0;
      save_settings();
    }
  } else {
    say("Erase failed: the error marker is kept");
  }
  last_dl_valid = false;
  download_window = false;   // the finished run is gone
  // Magnet key: switch off, ready for the next swipe to start a clean run. Still powered (no latch): start the new
  // run straight away, as before.
  if (done) {
    if (ok_reply) say(ok_reply);   // the reply must go out before the power does
    power_off("erased, ready for the next run (swipe the magnet to start it)");
  }
  start_or_resume();
  return done;
}

// X <count> <checksum>: sent by KilnDownload after it has checked a download and saved it to a file. The box
// erases only if both numbers match the last download (D) since power-up and nothing new has been stored since,
// so a reading taken after the download is never lost and a damaged or partial download never erases anything.
static bool whole_number(const char **p, uint32_t *value) {
  uint32_t v = 0;
  const char *s = *p;
  if (*s < '0' || *s > '9') return false;
  while (*s >= '0' && *s <= '9') {
    if (v > 400000000UL) return false;
    v = v * 10UL + (uint32_t)(*s++ - '0');
  }
  *value = v;
  *p = s;
  return true;
}

static void erase_after_download(const char *s) {
  uint32_t count, sum;
  if (!whole_number(&s, &count) || *s++ != ' ' || !whole_number(&s, &sum) || *s) {
    say("#not-erased,use X count checksum");
    return;
  }
  if (!last_dl_valid) say("#not-erased,no download since power-up");
  else if (count != last_dl_count || sum != last_dl_sum) say("#not-erased,does not match the last download");
  else if (!have_fram || flash_log_count() != count) say("#not-erased,new readings since the download");
  else if (!erase("#erased")) say("#not-erased,erase failed");
}

// Erasing needs two steps: E explains what will be lost, and only ERASE typed within ERASE_CONFIRM_MS erases.
// Anything else in between cancels, so a stray E (or an E typed into the wrong window) can't wipe a run.
#define ERASE_CONFIRM_MS 30000UL
static bool erase_asked;
static uint32_t erase_asked_ms;

static void ask_erase(void) {
  text("This erases all ");
  number((int32_t)(have_fram ? flash_log_count() : 0));
  say(" stored readings; the box then switches off, ready for the next run. Download them first (KilnDownload or D).");
  say("To erase, type ERASE within 30 s. Anything else cancels.");
  erase_asked = true;
  erase_asked_ms = hal_millis();
}

static void command(const char *c) {
  leds_from_ms = hal_millis();   // someone is at the box: show the LEDs for a while
  leds_for_ms = LED_AFTER_CMD_MS;
  window_from_ms = hal_millis();  // and keep it on for the download
  bool confirming = erase_asked && hal_millis() - erase_asked_ms <= ERASE_CONFIRM_MS;
  bool was_asked = erase_asked;
  erase_asked = false;   // the question only covers the very next command
  if (!strcmp(c, "ERASE")) {
    if (confirming) erase(NULL);
    else say(was_asked ? "Too late: send E again, then ERASE within 30 s" : "To erase: send E first, then ERASE");
    return;
  }
  if (was_asked) say("Erase cancelled: nothing was erased");
  if (!strcmp(c, "s")) status();
  else if (!strcmp(c, "d")) print_log();
  else if (!strcmp(c, "D")) download();
  else if (!strcmp(c, "E")) ask_erase();
  else if (!strcmp(c, "z")) zero_air();
  else if (c[0] == 'X' && c[1] == ' ') erase_after_download(c + 2);
  else if (c[0] == 't' && c[1] == ' ') set_clock(c + 2);
  else if (c[0] == 'p' && c[1] == ' ') set_pressure(c + 2);
  else if (c[0] == 'o' && c[1] == ' ') set_wheel(c + 2);
  else say("Commands: s status, d readings, D download, t date time, E erase (asks for ERASE), z zero air, p kPa, "
           "o mm per pulse");
}

static void read_serial(void) {
  int c;
  while ((c = hal_getc()) >= 0) {
    if (c == '\r' || c == '\n') {
      if (line_len) {
        line[line_len] = 0;
        line_len = 0;
        command(line);
      }
    } else if (line_len < sizeof(line) - 1) {
      line[line_len++] = (char)c;
    }
  }
}

// ---------------------------------------------------------------- start-up and main loop
void app_idle(void) { hal_kick(); }   // called during delays, downloads and erasing, so the watchdog stays quiet

void app_setup(void) {
  hal_init();
  hal_kick();
  have_fram = have_clock = reading_due = false;
  soft_clock = board_hot = have_good_time = battery_low = false;
  pending_flags = 0;
  last_humidity = 0;
  state = WAITING;
  last_reading_ms = last_poll_ms = 0;
  next_due = 0;
  line_len = 0;
  last_dl_valid = false;
  leds_from_ms = 0;
  leds_for_ms = LED_SHOW_MS;
  hal_delay_ms(200);
  say("Kiln Diagnostic Box");
#ifdef MPLAB_SIM_DEMO
  say("*** DEMO ONLY: simulated ND210, RTDs, clock and RAM log (96 records) ***");
  say("*** Remove MPLAB_SIM_DEMO before programming hardware ***");
#endif
  rtd_begin();
  have_clock = clock_present();
  have_fram = flash_present();
  if (have_fram) {
    if (flash_prepare_if_new()) say("New FRAM prepared");
    flash_log_begin();
    // The power failed while the last reading was being written: that reading is lost. The power cut itself is
    // noted on the next reading as usual (restart, and the gap in the times).
    if (flash_log_dropped_torn()) say("The last reading was cut short by a power cut (checksum wrong): it is dropped");
  }
  if (!have_fram || !settings_load(&cfg)) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.pressure_x100 = 10133;
  }
  // No setting yet, or the old rounded 0.25 ft default: use the wheel's real 75.0 mm (300 mm / 4 magnets)
  if (cfg.odo_mm_x10 == 0 || cfg.odo_mm_x10 == ODO_OLD_DEFAULT_MM_X10) cfg.odo_mm_x10 = ODO_DEFAULT_MM_X10;
  sensors_set_pressure((float)cfg.pressure_x100 / 100.0f);
  working = have_fram && have_clock;   // until the first reading shows more
  // The EEPROM marker is read at every start, whatever the FRAM shows: a restart never clears it
  read_fault_marker();
  last_fault_try_ms = 0;
  download_window = false;   // start_or_resume opens it for a finished run
  start_or_resume();
  show_leds();
  status();
  say(TEXT_HEADER);
}

void app_loop(void) {
  hal_kick();
  read_serial();
  show_leds();
  // A marker that did not store, or was found cut short at start-up, is written again every 30 s (not in WAITING:
  // with no run going, a cut-short marker already reads as an error)
  if (state != WAITING && run_error && !fault_saved && hal_millis() - last_fault_try_ms >= READING_MS) save_fault();
  // Second magnet swipe: switch off. Every reading so far is already in the FRAM; the error marker is saved first.
  if (hal_magnet_swiped()) {
    if (run_error && !fault_saved) save_fault();
    download_window = false;
    power_off(state == RECORDING ? "magnet swiped (the run so far is kept; swipe again to carry it on)"
                                 : "magnet swiped");
  }
  if (state != FINISHED && reading_is_due()) {
    uint32_t t = now();
    reading_due = false;
    last_reading_ms = hal_millis();
    // The next reading is 30 s of clock time after this one. After a long gap it comes 30 s from now,
    // not in a burst to catch up.
    next_due = (next_due && t < next_due + READING_S) ? next_due + READING_S : t + READING_S;
    take_reading();
    check_finished();
    if (state == FINISHED) end_of_run();
  }
  // Powered up by the magnet with a finished run: switch off once nobody has used the serial port for 30 min
  if (download_window && hal_millis() - window_from_ms >= DOWNLOAD_WINDOW_MS) {
    download_window = false;
    power_off("no download for 30 min (swipe the magnet again to download)");
  }
  // Low power: hibernate the FRAM and sleep until the next crystal second, odometer change or serial input.
  // hal_sleep returns at once when it isn't safe to sleep (see hal.h).
  if (have_fram) flash_sleep();
  hal_sleep();
}
