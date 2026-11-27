// PIC18F27Q43 chip setup. Build with MPLAB XC8 in C99 mode. This file is not used by the PC simulator.
#include <xc.h>

#include "app.h"
#include "hal.h"

// Configuration bits. They compile with XC8 v4.00 and PIC18F-Q_DFP 1.31.492 (build_firmware.ps1); check them in
// MPLAB X (Window > Target Memory Views > Configuration Bits) before programming. Not yet run on a real board.
#pragma config FEXTOSC = OFF, RSTOSC = HFINTOSC_64MHZ   // internal 64 MHz clock
#pragma config MVECEN = OFF                             // one interrupt vector
#pragma config BOREN = SBORDIS                          // brown-out reset always on...
#pragma config BORV = VBOR_2P85                         // ...below 2.85 V, so a sagging battery resets cleanly
#pragma config PWRTS = PWRT_64                          // wait 64 ms after power-up for the supply to settle
#pragma config WDTE = ON                                // watchdog on: a stuck program resets the PIC
#pragma config WDTCPS = WDTCPS_12                       // after about 4 s without hal_kick()
#pragma config WDTCWS = WDTCWS_7, WDTCCS = LFINTOSC     // no window; runs from the 31 kHz oscillator

#ifdef MPLAB_SIM_DEMO
static uint32_t demo_ms, demo_epoch = 946684800UL, demo_epoch_ms, demo_odo_ms;
static int16_t demo_odo;
static bool demo_fault;
#endif
#define RX_SIZE 32
#define EPOCH_2000 946684800UL

static volatile uint32_t ticks;
static uint8_t reset_cause;
static bool nvm_write_cut;     // WRERR was set at start-up: a reset cut an EEPROM write short
static volatile char rx_ring[RX_SIZE];
static uint8_t rx_head, rx_tail;
static volatile uint32_t last_rx_ms;   // ticks at the last serial activity (keeps the PIC awake for a while)
static volatile bool rx_seen;          // any serial activity since power-up
static volatile bool irq_seen;         // an interrupt ran (set by the crystal second and interrupt-on-change)

// Clock: seconds since 1970, counted by the Timer1 interrupt. It lives in RAM, so a reset loses it.
static volatile uint32_t clock_epoch = EPOCH_2000;
static volatile uint32_t last_second_ms;   // hal_millis() at the last Timer1 second, to notice a stopped crystal
static bool clock_running, clock_set;

// Odometer: two reed switches, A on RB4 and B on RB5, sampled every 1 ms by the Timer0 interrupt. Each one is
// debounced on its own: a new level must hold for ODO_STEADY_MS before it counts, so a bouncing contact changes
// it once. The switches sit a quarter of a magnet spacing apart, so their closings overlap (quadrature):
//   forward (A leads):   neither -> A -> A+B -> B -> neither   = +4 quarter steps = one pulse forward
//   backward (B leads):  neither -> B -> A+B -> A -> neither   = -4 quarter steps = one pulse backward
// Each debounced change of one switch is one quarter step, +1 or -1 depending on the other switch, so the count
// goes down when the line moves back and a wheel rocking on one magnet adds nothing. At the line speed a pulse
// comes about every 3 minutes.
#define ODO_STEADY_MS 10
static volatile int32_t odo_quarters;    // quarter steps, forward minus backward
static uint8_t odo_run_a, odo_run_b;     // ms each pin has read differently from its debounced level
static bool odo_a, odo_b;                // debounced: true = switch closed (pin pulled low)

// One switch has changed. Forward (A leads B): A's new state differs from B's, and B's new state matches A's.
static void odo_step_a(void) { odo_quarters += (odo_a != odo_b) ? 1 : -1; }
static void odo_step_b(void) { odo_quarters += (odo_b == odo_a) ? 1 : -1; }

// Magnet key on RA5 (see hal.h): low = magnet on the reed. Debounced like the odometer, 20 ms.
#define MAGNET_STEADY_MS 20
static uint8_t magnet_run;            // ms RA5 has read differently from magnet_on
static bool magnet_on;                // debounced: true = magnet on the reed
static bool magnet_armed;             // the reed has been seen open since power-up (the ON swipe is over)
static bool magnet_closed_armed;      // closed again after arming: the next opening is a swipe
static volatile bool magnet_swipe;    // a whole swipe (close, then open) has happened

void __interrupt() isr(void) {
  if (PIR3bits.TMR0IF) {
    PIR3bits.TMR0IF = 0;
    ticks++;
    bool a = !PORTBbits.RB4, b = !PORTBbits.RB5;   // low = closed
    if (a == odo_a) {
      odo_run_a = 0;
    } else if (++odo_run_a >= ODO_STEADY_MS) {
      odo_a = a;
      odo_run_a = 0;
      odo_step_a();
    }
    if (b == odo_b) {   // handled after A, so the two never change in the same step
      odo_run_b = 0;
    } else if (++odo_run_b >= ODO_STEADY_MS) {
      odo_b = b;
      odo_run_b = 0;
      odo_step_b();
    }
    bool m = !PORTAbits.RA5;
    if (m == magnet_on) {
      magnet_run = 0;
    } else if (++magnet_run >= MAGNET_STEADY_MS) {
      magnet_on = m;
      magnet_run = 0;
      if (!m) {                        // the magnet has left the reed
        if (magnet_closed_armed) magnet_swipe = true;
        magnet_armed = true;
        magnet_closed_armed = false;
      } else if (magnet_armed) {
        magnet_closed_armed = true;
      }
    }
  }
  // Interrupt-on-change: an odometer reed (RB4, RB5), the magnet key (RA5) or the serial RX line (RC7) changed. Its only job is to wake
  // the PIC from sleep; the odometer itself is still debounced and counted by the 1 ms Timer0 tick above, which
  // runs again as soon as the PIC is awake.
  if (PIR0bits.IOCIF) {
    irq_seen = true;
    if (IOCCFbits.IOCCF7) last_rx_ms = ticks, rx_seen = true;   // a start bit: someone is sending
    IOCBF &= (uint8_t)~0x30;     // clear RB4, RB5
    IOCAF &= (uint8_t)~0x20;     // clear RA5
    IOCCF &= (uint8_t)~0x80;     // clear RC7
  }
  // Timer1 counts 32,768 crystal cycles a second. Setting the top bit after each overflow leaves 32,768 counts
  // to the next one, so it overflows exactly once a second. TMR1L is near 0 here, so the change cannot clash
  // with its carry into TMR1H.
  if (PIR3bits.TMR1IF) {
    TMR1H |= 0x80;
    PIR3bits.TMR1IF = 0;
    clock_epoch++;
    last_second_ms = ticks;
    irq_seen = true;
  }
}

// The UART only holds two bytes, so this also runs while waiting to send.
static void rx_poll(void) {
  while (!U1FIFObits.RXBE) {
    uint8_t next = (uint8_t)((rx_head + 1) % RX_SIZE);
    char c = (char)U1RXB;
    if (next != rx_tail) {
      rx_ring[rx_head] = c;
      rx_head = next;
    }
    last_rx_ms = ticks;
    rx_seen = true;
  }
}

void hal_init(void) {
  // Magnet key: RA2 high = stay on, low = switch off (see hal.h). The latch holds itself on through its 100 kohm
  // hold resistor, so a floating RA2 (before this line, or during any reset) also stays on. Driven high first
  // thing anyway, so it is never left floating once the PIC runs.
  LATAbits.LATA2 = 1;
  TRISAbits.TRISA2 = 0;
  // Why did the PIC start? PCON0 bits are 0 when that event happened: nPOR power-on, nBOR brown-out,
  // nRWDT watchdog. A power-on also clears nBOR, so it is checked first. Then the bits are set again.
  if (!PCON0bits.nPOR) reset_cause = RESET_POWER_ON;
  else if (!PCON0bits.nBOR) reset_cause = RESET_BROWN_OUT;
  else if (!PCON0bits.nRWDT) reset_cause = RESET_WATCHDOG;
  else reset_cause = RESET_OTHER;
  PCON0 = 0x3F;
  nvm_write_cut = NVMCON1bits.WRERR;   // an EEPROM write was cut short by the reset
  NVMCON1bits.WRERR = 0;

  ANSELA = 0;
  ANSELB = 0;
  ANSELC = 0;

  // Chip selects high before they become outputs, so nothing is selected during start-up.
  LATA = 0x07;                  // RA0 RA1 MAX31865 chip selects high; RA2 high = stay on
  TRISA = 0xF8;                 // RA2 output (low = switch off); RA3 RA4 DRDY stay inputs; RA5 magnet key sense input
  WPUAbits.WPUA5 = 1;           // RA5: pulled up; the reed pulls it low through a 1N4148 (see hal.h)
  INLVLAbits.INLVLA5 = 0;       // TTL input level (low below 0.8 V), so the diode's ~0.5 V reads as low
  LATB = 0x03;                  // RB0 FRAM chip select; RB1 SCK idles high (SPI mode 3)
  TRISB = 0xF4;                 // RB0 RB1 RB3 outputs, RB2 MISO input (shared by the FRAM and both MAX31865s)
  LATC = 0;                     // both LEDs off until the firmware decides
  TRISC = 0x9B;                 // RC0 RC1 crystal (inputs, no pull-ups); RC2 red LED out; RC5 green LED out;
                                // RC6 TX out; RC3 RC4 start released (I2C)
  WPUBbits.WPUB2 = 1;           // a dead chip reads as all 1s, which the firmware treats as a fault
  WPUBbits.WPUB4 = 1;           // RB4 odometer reed A (TRISB bit 4 = 1); add outside pull-ups for a long cable
  WPUBbits.WPUB5 = 1;           // RB5 odometer reed B (TRISB bit 5 = 1)
  WPUCbits.WPUC7 = 1;           // RC7 serial RX: held high (idle) when the PICkit 5 is unplugged, so a floating line
                                // can't wake the PIC or keep it awake with noise
  __delay_us(100);              // let the pull-ups charge the cable
  odo_a = !PORTBbits.RB4;       // a wheel resting on a magnet is not counted at start-up
  odo_b = !PORTBbits.RB5;
  odo_run_a = odo_run_b = 0;
  odo_quarters = 0;
  magnet_on = !PORTAbits.RA5;   // usually true: the magnet that switched the box on is still on the reed
  magnet_armed = !magnet_on;    // already gone: the ON swipe is over
  magnet_closed_armed = false;
  magnet_run = 0;
  magnet_swipe = false;

  // Interrupt-on-change wakes the PIC from sleep: both edges of each odometer reed, and the falling edge of the
  // serial RX line (the start bit of the first character, which is lost; KilnDownload sends a spare line first).
  IOCBP = 0x30;                 // RB4, RB5 rising
  IOCBN = 0x30;                 // RB4, RB5 falling
  IOCCN = 0x80;                 // RC7 falling
  IOCAP = 0x20;                 // RA5 magnet key, both edges
  IOCAN = 0x20;
  IOCAF = 0;
  IOCBF = 0;
  IOCCF = 0;
  PIE0bits.IOCIE = 1;

  // Timer0: 64 MHz / 4 / 16 = 1 MHz. Counting 0 to 249 gives 4 kHz, and the postscaler brings it to 1 ms.
  T0CON1 = 0x44;                // FOSC/4, prescaler 1:16
  TMR0H = 249;
  T0CON0 = 0x83;                // enabled, 8-bit, postscaler 1:4 gives 1 kHz
  PIR3bits.TMR0IF = 0;
  PIE3bits.TMR0IE = 1;

  // UART1: 115200 baud on RC6 TX, RC7 RX.
  RC6PPS = 0x20;                // U1TX
  U1RXPPS = 0x17;               // RC7
  U1BRGH = 0;
  U1BRGL = 138;                 // 64 MHz / (4 x 139) = 115108 baud
  U1CON0 = 0xB0;                // high speed, TX on, RX on, 8-bit
  U1CON2 = 0x80;                // keep receiving after an overflow
  U1CON1 = 0x80;                // serial port on

  INTCON0bits.GIE = 1;
}

uint8_t hal_reset_cause(void) { return reset_cause; }

// The count is 32 bits, so the interrupt is held off while it is read or written. Whole pulses, rounded toward
// zero, so a wheel part-way between magnets is not counted until it gets there.
int16_t hal_odo_count(void) {
#ifdef MPLAB_SIM_DEMO
  return demo_odo + (int16_t)((demo_ms-demo_odo_ms)/164000UL);
#endif

  INTCON0bits.GIE = 0;
  int32_t q = odo_quarters;
  INTCON0bits.GIE = 1;
  int32_t n = q / 4;   // C division rounds toward zero, the same both ways
  if (n > INT16_MAX) n = INT16_MAX;
  if (n < INT16_MIN) n = INT16_MIN;
  return (int16_t)n;
}

void hal_odo_set(int16_t pulses) {
#ifdef MPLAB_SIM_DEMO
  demo_odo=pulses; demo_odo_ms=demo_ms;
  return;
#endif

  INTCON0bits.GIE = 0;
  odo_quarters = (int32_t)pulses * 4;
  INTCON0bits.GIE = 1;
}

// ---- Clock: Timer1 on the secondary oscillator (SOSC), CM7V-T1A 32.768 kHz crystal on RC1 SOSCI / RC0 SOSCO.
// Register values from the PIC18F27Q43 online datasheet: OSCEN.SOSCEN, OSCSTAT.SOR, T1CLK = 00111 (SOSC),
// T1CON SYNC (bit 2) = 1 so the timer counts the crystal directly, TMR1IF = PIR3 bit 4.
// OSCCON3.SOSCPWR is left at its reset value, 1 (high-power mode), which drives the crystal hardest when hot.
bool hal_clock_start(void) {
#ifdef MPLAB_SIM_DEMO
  clock_running = true;
  return true;
#endif

  OSCENbits.SOSCEN = 1;
  uint32_t start = hal_millis();
  while (!OSCSTATbits.SOR) {    // a 32 kHz crystal can take a second or more to start
    CLRWDT();
    if (hal_millis() - start > 3000) return false;
  }
  T1CON = 0;
  T1GCON = 0;                   // no gate: always counting
  T1CLK = 0x07;                 // SOSC
  TMR1H = 0x80;                 // first overflow after 32,768 counts: 1 s
  TMR1L = 0;
  PIR3bits.TMR1IF = 0;
  PIE3bits.TMR1IE = 1;
  T1CON = 0x05;                 // prescaler 1:1, not synchronized, 8-bit register access, on
  last_second_ms = hal_millis();
  clock_running = true;
  return true;
}

bool hal_clock_is_set(void) { return clock_set; }

bool hal_clock_get(uint32_t *epoch) {
#ifdef MPLAB_SIM_DEMO
  *epoch = demo_epoch + (demo_ms-demo_epoch_ms)/1000UL;
  return true;
#endif

  if (!clock_running) return false;
  INTCON0bits.GIE = 0;
  uint32_t e = clock_epoch, last = last_second_ms, now = ticks;
  INTCON0bits.GIE = 1;
  if (now - last > 3000) return false;   // no second for 3 s: the crystal has stopped
  *epoch = e;
  return true;
}

bool hal_clock_set(uint32_t epoch) {
#ifdef MPLAB_SIM_DEMO
  demo_epoch=epoch; demo_epoch_ms=demo_ms; clock_set=true;
  return true;
#endif

  if (!clock_running) return false;
  INTCON0bits.GIE = 0;
  T1CONbits.ON = 0;
  TMR1H = 0x80;                 // the new second starts now
  TMR1L = 0;
  PIR3bits.TMR1IF = 0;
  clock_epoch = epoch;
  last_second_ms = ticks;
  T1CONbits.ON = 1;
  INTCON0bits.GIE = 1;
  clock_set = true;
  return true;
}

// ---- Board temperature: the PIC's temperature indicator, read by the ADC against the 2.048 V FVR.
// Microchip measures each chip at 90 C and stores a gain and offset in the Device Information Area
// (TSLR1 gain at 2C0024h, TSLR3 offset at 2C0028h, low range, measured at VDD = 3 V). Datasheet formula:
// T (C) = ((ADC x gain) / 256 + offset) / 10. The datasheet gives no accuracy figure; expect several degrees,
// which is still enough to show overheating. Check it against a thermometer once on the real board.
static uint16_t dia_word(uint32_t address) {
  TBLPTRU = (uint8_t)(address >> 16);
  TBLPTRH = (uint8_t)(address >> 8);
  TBLPTRL = (uint8_t)address;
  asm("TBLRD*+");
  uint8_t lo = TABLAT;
  asm("TBLRD*+");
  return (uint16_t)(((uint16_t)TABLAT << 8) | lo);
}

bool hal_board_temp(int16_t *centi_c) {
#ifdef MPLAB_SIM_DEMO
  *centi_c = 2500 + (int16_t)((demo_ms/60000UL > 120 ? 120 : demo_ms/60000UL)*3500UL/120);
  return true;
#endif

  int16_t gain = (int16_t)dia_word(0x2C0024UL), offset = (int16_t)dia_word(0x2C0028UL);
  if ((uint16_t)gain == 0xFFFF || gain == 0) return false;   // no calibration stored

  FVRCON = 0xA2;                // FVR on, temperature indicator on, low range, ADC buffer 2.048 V
  uint8_t wait = 0;
  while (!FVRCONbits.RDY) {
    __delay_us(10);
    if (++wait > 100) return false;
  }
  ADREF = 0x03;                 // VREF+ = FVR, VREF- = VSS
  ADCON0 = 0x94;                // ADC on, ADCRC clock, right-justified
  ADPCH = 0x3C;                 // temperature indicator
  __delay_us(30);               // at least 25 us of acquisition time

  int32_t sum = 0;
  for (uint8_t i = 0; i < 16; i++) {   // Microchip suggests averaging several readings
    ADCON0bits.GO = 1;
    while (ADCON0bits.GO) {}
    sum += (int32_t)(((uint16_t)ADRESH << 8) | ADRESL);
  }
  ADCON0 = 0;
  FVRCON = 0;

  int32_t tenths = sum * gain / (256L * 16L) + offset;   // deg C x 10
  if (tenths < -400 || tenths > 1500) return false;
  *centi_c = (int16_t)(tenths * 10);
  return true;
}

// ---- Supply voltage: the ADC converts FVR buffer 1 (1.024 V) with VREF+ = VDD, so VDD = FVR x 4095 / ADC.
// Microchip measures each chip's FVR and stores it in mV in the Device Information Area (FVRA1X at 2C0030h),
// which removes most of the FVR's tolerance. ADPCH 3Eh is FVR buffer 1 (3Ch is the temperature indicator).
#define FVR_NOMINAL_MV 1024
bool hal_supply_mv(uint16_t *mv) {
#ifdef MPLAB_SIM_DEMO
  *mv=3500;
  return true;
#endif

  uint16_t fvr_mv = dia_word(0x2C0030UL);
  if (fvr_mv < 900 || fvr_mv > 1150) fvr_mv = FVR_NOMINAL_MV;   // not stored: use the nominal value

  FVRCON = 0x81;                // FVR on, temperature indicator off, ADC buffer 1x (1.024 V)
  uint8_t wait = 0;
  while (!FVRCONbits.RDY) {
    __delay_us(10);
    if (++wait > 100) return false;
  }
  ADREF = 0x00;                 // VREF+ = VDD, VREF- = VSS
  ADCON0 = 0x94;                // ADC on, ADCRC clock, right-justified
  ADPCH = 0x3E;                 // FVR buffer 1
  __delay_us(30);

  uint32_t sum = 0;
  for (uint8_t i = 0; i < 16; i++) {
    ADCON0bits.GO = 1;
    while (ADCON0bits.GO) {}
    sum += ((uint16_t)ADRESH << 8) | ADRESL;
  }
  ADCON0 = 0;
  FVRCON = 0;

  if (sum < 16UL * 600UL) return false;   // above 7 V or a bad conversion: not a real reading
  uint32_t v = (uint32_t)fvr_mv * 4095UL * 16UL / sum;
  if (v > 6000UL) return false;
  *mv = (uint16_t)v;
  return true;
}

void hal_kick(void) { CLRWDT(); }

void hal_power_off(void) {
#ifdef MPLAB_SIM_DEMO
  return;
#endif

  while (!U1ERRIRbits.TXMTIF) {}   // let the last message finish sending
  LATAbits.LATA2 = 0;              // pulls the 2N7000 gate low: the latch releases and the power goes off here
  for (uint8_t i = 0; i < 100; i++) {
    CLRWDT();
    __delay_ms(10);
  }
  LATAbits.LATA2 = 1;              // still powered (no latch, a bench supply, or the magnet is on the reed): stay on
}

bool hal_magnet_swiped(void) {
#ifdef MPLAB_SIM_DEMO
  return false;
#endif

  INTCON0bits.GIE = 0;
  bool s = magnet_swipe;
  magnet_swipe = false;
  INTCON0bits.GIE = 1;
  return s;
}

void hal_leds(bool green, bool red) {
  LATCbits.LATC5 = green;
  LATCbits.LATC2 = red;
}

// ---- Fault marker: one byte of data EEPROM at 380000h (the Q43's EEPROM is 380000h-3803FFh, 1 KB).
// NVMCON1.CMD 000 reads a byte, 011 writes a byte. A write needs the 55h/AAh unlock with interrupts off, and
// takes up to 11 ms. An erased byte reads FFh, so a new chip reads as "no fault".
#define FAULT_YES 0xA5
#define FAULT_NO  0xFF

static uint8_t fault_byte_read(void) {
  NVMADRU = 0x38;
  NVMADRH = 0x00;
  NVMADRL = 0x00;
  NVMCON1bits.CMD = 0;
  NVMCON0bits.GO = 1;
  while (NVMCON0bits.GO) {}
  return NVMDATL;
}

// True only when the byte reads back as the value asked for. Tried up to 3 times; NVMCON1.WRERR is set by the
// chip when a write is stopped part-way (for example by a reset), and is cleared before each try.
#define FAULT_TRIES 3
static bool fault_byte_write(uint8_t value) {
  for (uint8_t i = 0; i < FAULT_TRIES; i++) {
    if (fault_byte_read() == value) return true;   // each write wears the cell, so only write a change
    NVMDATL = value;                      // fault_byte_read left the address set
    NVMCON1bits.WRERR = 0;
    NVMCON1bits.CMD = 3;
    INTCON0bits.GIE = 0;                  // the unlock sequence must not be interrupted
    NVMLOCK = 0x55;
    NVMLOCK = 0xAA;
    NVMCON0bits.GO = 1;
    INTCON0bits.GIE = 1;
    while (NVMCON0bits.GO) CLRWDT();
    bool failed = NVMCON1bits.WRERR;
    NVMCON1bits.CMD = 0;
    if (!failed && fault_byte_read() == value) return true;
  }
  return false;
}

// A write cut short by losing power shows as a byte that is neither value; one cut by another reset sets WRERR,
// which hal_init saves in nvm_write_cut. Both count as an error until the marker is written again.
uint8_t hal_fault_read(void) {
#ifdef MPLAB_SIM_DEMO
  return demo_fault ? FAULT_SET : FAULT_NONE;
#endif

  uint8_t b = fault_byte_read();
  if (b == FAULT_YES) return FAULT_SET;
  if (b == FAULT_NO && !nvm_write_cut) return FAULT_NONE;
  return FAULT_UNSURE;
}
bool hal_mark_fault(bool fault) {
#ifdef MPLAB_SIM_DEMO
  demo_fault=fault;
  return true;
#endif

  if (!fault_byte_write(fault ? FAULT_YES : FAULT_NO)) return false;
  nvm_write_cut = false;   // the marker is now confirmed, so an earlier cut-short write no longer matters
  return true;
}

// ---- Low power: sleep between readings ----
// The crystal's Timer1 runs on in sleep (not synchronized, so it doesn't need the main clock) and wakes the PIC
// every second; Timer0 stops, so hal_millis() is moved on by the time slept, measured on the crystal.
// Position within the current crystal second, 0..32767, read with interrupts off. Timer1 is reloaded to 8000h after
// each overflow; if the overflow has happened but its interrupt hasn't run yet, the timer is counting from 0.
static void crystal_position(uint32_t *second, uint16_t *pos) {
  uint8_t h, l;
  do {
    h = TMR1H;
    l = TMR1L;
  } while (h != TMR1H);
  uint16_t t = (uint16_t)(((uint16_t)h << 8) | l);
  uint32_t s = clock_epoch;
  if (PIR3bits.TMR1IF && t < 0x8000) {
    s++;                         // overflowed before the read: a new second has started
    *pos = t;
  } else {
    *pos = (uint16_t)(t - 0x8000);
  }
  *second = s;
}

void hal_sleep(void) {
#ifdef MPLAB_SIM_DEMO
  demo_ms += 100UL;
  __delay_ms(2);
  return;
#endif

  if (!clock_running) return;                         // nothing would wake the PIC on time
  if (odo_run_a || odo_run_b) return;                 // an odometer change is being debounced
  if ((!PORTBbits.RB4) != odo_a || (!PORTBbits.RB5) != odo_b) return;   // a change not yet seen
  if (magnet_run || (!PORTAbits.RA5) != magnet_on || magnet_swipe) return;   // the magnet key is being swiped
  rx_poll();
  if (rx_head != rx_tail) return;                     // a command is waiting
  if (!U1ERRIRbits.TXMTIF) return;                    // still sending a character
  INTCON0bits.GIE = 0;
  uint32_t since_rx = ticks - last_rx_ms;
  bool talking = rx_seen && since_rx < HAL_AWAKE_AFTER_RX_MS;
  uint32_t s0;
  uint16_t p0;
  crystal_position(&s0, &p0);
  INTCON0bits.GIE = 1;
  if (talking) return;

  irq_seen = false;
  CLRWDT();
  SLEEP();                       // wakes on the next crystal second, a reed or magnet change, or serial input
  NOP();

  // Woken without an interrupt: that was the watchdog (about 4 s), so the crystal has stopped - its once-a-second
  // tick would have come first. Stop sleeping and let the firmware carry on from the PIC's own oscillator; it
  // marks those readings with the clock-fault flag, as it does for a crystal that stops while awake.
  if (!irq_seen) {
    INTCON0bits.GIE = 0;
    ticks += 4000UL;
    clock_running = false;
    INTCON0bits.GIE = 1;
    return;
  }

  // Awake again (any interrupt that woke the PIC has run). Move the millisecond count on by the time slept.
  INTCON0bits.GIE = 0;
  uint32_t s1;
  uint16_t p1;
  crystal_position(&s1, &p1);
  int32_t counts = (int32_t)(s1 - s0) * 32768L + (int32_t)p1 - (int32_t)p0;
  if (counts > 0) ticks += (uint32_t)(((uint32_t)counts * 1000UL) >> 15);   // crystal counts to ms
  last_second_ms = ticks;        // the crystal was running throughout, or the PIC would not have woken on time
  INTCON0bits.GIE = 1;
}

uint32_t hal_millis(void) {
#ifdef MPLAB_SIM_DEMO
  return demo_ms;
#endif

  INTCON0bits.GIE = 0;
  uint32_t t = ticks;
  INTCON0bits.GIE = 1;
  return t;
}

void hal_delay_ms(uint16_t ms) {
#ifdef MPLAB_SIM_DEMO
  demo_ms += ms;
  app_idle();
  return;
#endif

  uint32_t start = hal_millis();
  while (hal_millis() - start < ms) {
    rx_poll();
    app_idle();
  }
}

void hal_putc(char c) {
  while (U1FIFObits.TXBF) rx_poll();
  U1TXB = (uint8_t)c;
}

int hal_getc(void) {
  rx_poll();
  if (rx_head == rx_tail) return -1;
  char c = rx_ring[rx_tail];
  rx_tail = (uint8_t)((rx_tail + 1) % RX_SIZE);
  return (uint8_t)c;
}

void main(void) {
  app_setup();
  for (;;) app_loop();
}
