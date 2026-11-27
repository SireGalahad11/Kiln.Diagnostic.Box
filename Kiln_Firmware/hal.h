// Everything that touches the chip is behind this file, so the same code also runs in the PC simulator.
// Pins follow the PIC18F27Q43 schematic: the MAX31865s share the FRAM's SPI bus, and the 32.768 kHz crystal
// (CM7V-T1A) is on RC0 SOSCO / RC1 SOSCI.
#ifndef HAL_H
#define HAL_H
#include <stdbool.h>
#include <stdint.h>

void hal_init(void);          // all chip selects go high here, before any bus traffic
uint32_t hal_millis(void);
void hal_delay_ms(uint16_t ms);
void hal_putc(char c);
int hal_getc(void);           // -1 when nothing has arrived
void app_idle(void);          // the firmware's background work, called during delays
void hal_kick(void);          // tells the watchdog the firmware is still running (it resets the PIC after ~4 s)
// Low power: puts the PIC to sleep until the next wake-up: the crystal's once-a-second tick, an odometer reed
// changing, or a character arriving on the serial port. Returns at once, without sleeping, when sleeping isn't
// safe: no crystal running (nothing would wake it on time), an odometer change still being debounced, serial
// input waiting, a character still being sent, or serial activity in the last HAL_AWAKE_AFTER_RX_MS (someone
// is typing or KilnDownload is talking to the box). hal_millis() keeps counting through the sleep.
#define HAL_AWAKE_AFTER_RX_MS 60000UL
void hal_sleep(void);
// Magnet key power switch (order list #5-#7): a magnet swiped past the reed switch turns the soft latch on, and the
// latch then holds itself on: the 2N7000's gate is fed from the switched 3.3 V rail through a 100 kohm hold resistor,
// and RA2 (pin 4) connects to the same gate. RA2 high = stay on, low = switch off. While RA2 floats (before the
// firmware starts, and during any watchdog or brown-out reset) the resistor keeps the gate high, so the power stays
// on; no hold capacitor or gate pull-down is needed. RA2 sinks the resistor's ~33 uA easily when it drives low.
// hal_power_off drives RA2 low for 1 s to switch off. If the power is still on afterwards (no latch fitted, a bench
// supply, or the magnet still on the reed) it drives RA2 high again and returns, and the firmware carries on.
void hal_power_off(void);
// Second magnet swipe = off. The reed's ON node also reaches RA5 (pin 7) through a 1N4148 (cathode to the reed),
// so RA5 reads low while the magnet is on the reed. RA5 has the PIC's weak pull-up and a TTL input level, so the
// diode's ~0.5 V reads as low. The swipe that switched the box on is ignored: the reed must first be seen open, then
// a closing and opening again (each held 20 ms) is one swipe. Acting on the opening means the magnet has left the
// reed, so it can't hold the power on through the reed when the PIC releases the latch.
// True once per swipe.
bool hal_magnet_swiped(void);

enum { RESET_POWER_ON, RESET_BROWN_OUT, RESET_WATCHDOG, RESET_OTHER };
uint8_t hal_reset_cause(void);   // why the PIC last started, read once in hal_init

// Clock: Timer1 counting the 32.768 kHz crystal, one interrupt a second. The count is in RAM, so every reset
// starts it again from 2000-01-01 and hal_clock_is_set() is false until hal_clock_set().
bool hal_clock_start(void);         // waits up to 3 s for the crystal; false if it never starts
bool hal_clock_is_set(void);
bool hal_clock_get(uint32_t *epoch);   // false if the crystal is missing or has stopped
bool hal_clock_set(uint32_t epoch);
// The PIC's own temperature indicator, with Microchip's factory calibration: the electronics, deg C x 100.
bool hal_board_temp(int16_t *centi_c);
// The supply in mV. There is no regulator: the Saft LSH 20-150 cell on J4 is VDD. No divider is needed: the
// ADC measures the PIC's own 1.024 V reference against VDD. The cell stays near 3.5-3.6 V for most of its life,
// so a falling supply means a nearly empty battery.
bool hal_supply_mv(uint16_t *mv);
// Odometer: measuring wheel 300 mm round with 4 magnets, read by two reed switches: A on RB4 (pin 25) and B on
// RB5 (pin 26). Each switch pulls its pin to GND when a magnet passes (pull-ups to 3.3 V). Mount B a quarter of
// a magnet spacing (22.5 degrees of the wheel) from A, so for part of each pass both are closed: the order they
// close in gives the direction. One magnet passing forward is +1 pulse, backward is -1 pulse; 75.0 mm each
// (0.2461 ft). Each switch must hold a new level for 10 ms, so contact bounce is not counted.
// The count is net pulses (forward minus backward) and lives in RAM, so after a restart the firmware puts it
// back from the last stored reading with hal_odo_set.
int16_t hal_odo_count(void);
void hal_odo_set(int16_t pulses);
// Diagnostic LEDs, high = on: green D1 on RC5 (pin 16) through R8, red D2 on RC2 (pin 13) through R9.
void hal_leds(bool green, bool red);
// "This run had an error", kept in the PIC's own data EEPROM, apart from the FRAM. It survives a power cut even
// when the error was that the FRAM could not store a reading. Written when the first error happens, and
// cleared only by a successful E (erase), never by a restart: a dead FRAM looks like an empty log.
// hal_mark_fault reads the byte back and returns false if it could not be stored; the firmware then tries again.
// hal_fault_read gives FAULT_NONE only when the byte is exactly "clear" and no EEPROM write was cut short by a
// reset. Anything else (a half-written byte, or WRERR set at start-up) is FAULT_UNSURE, treated as an error.
enum { FAULT_NONE, FAULT_SET, FAULT_UNSURE };
uint8_t hal_fault_read(void);
bool hal_mark_fault(bool fault);

#ifdef SIM
#include "sim_pins.h"
#else
#ifndef _XTAL_FREQ
#define _XTAL_FREQ 64000000UL
#endif
#include <xc.h>

// One SPI bus, mode 3 (SCK idles high), for the FRAM and both MAX31865s.
#define CS_RTD1(v)     (LATAbits.LATA0 = (v))
#define CS_RTD2(v)     (LATAbits.LATA1 = (v))
#define CS_FLASH(v)    (LATBbits.LATB0 = (v))   // U8 FRAM
#define SPI_SCK(v)     (LATBbits.LATB1 = (v))
#define SPI_MOSI(v)    (LATBbits.LATB3 = (v))
#define SPI_MISO()     (PORTBbits.RB2)
// I2C lines are never driven high: 0 in TRIS pulls low, 1 lets R3/R4 pull high.
#define I2C_SCL_LOW()      (TRISCbits.TRISC3 = 0)
#define I2C_SCL_RELEASE()  (TRISCbits.TRISC3 = 1)
#define I2C_SDA_LOW()      (TRISCbits.TRISC4 = 0)
#define I2C_SDA_RELEASE()  (TRISCbits.TRISC4 = 1)
#define I2C_SCL_READ()     (PORTCbits.RC3)
#define I2C_SDA_READ()     (PORTCbits.RC4)
#define I2C_DELAY()        __delay_us(4)
#endif

#endif
