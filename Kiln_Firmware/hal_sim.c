#include "hal.h"
#include "app.h"
#include "flash_log.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t ms, epoch = 946684800UL, clock_ms, odo_ms;
static int16_t odo;
static bool clock_running, clock_set, fault;
void hal_init(void) {}
uint32_t hal_millis(void) { return ms; }
void hal_delay_ms(uint16_t n) { ms += n; app_idle(); }
void hal_putc(char c) { putchar(c); }
int hal_getc(void) { return -1; }
void hal_kick(void) {}
void hal_sleep(void) { ms += 1000; }
void hal_power_off(void) {}
bool hal_magnet_swiped(void) { return false; }
uint8_t hal_reset_cause(void) { return RESET_POWER_ON; }
bool hal_clock_start(void) { clock_running = true; return true; }
bool hal_clock_is_set(void) { return clock_set; }
bool hal_clock_get(uint32_t *v) { *v = epoch + (ms-clock_ms)/1000; return clock_running; }
bool hal_clock_set(uint32_t v) { epoch=v; clock_ms=ms; clock_set=true; return clock_running; }
bool hal_board_temp(int16_t *v) { uint32_t m=ms/60000; if(m>120)m=120; *v=2500+3500*m/120; return true; }
bool hal_supply_mv(uint16_t *v) { *v=3500; return true; }
int16_t hal_odo_count(void) { return odo+(int16_t)((ms-odo_ms)/164000); }
void hal_odo_set(int16_t v) { odo=v; odo_ms=ms; }
void hal_leds(bool green, bool red) { (void)green; (void)red; }
uint8_t hal_fault_read(void) { return fault ? FAULT_SET : FAULT_NONE; }
bool hal_mark_fault(bool v) { fault=v; return true; }
int main(void) {
    app_setup();
    while (flash_log_count() < LOG_CAPACITY && ms < 3000000UL) app_loop();
    for (uint32_t i=0; i<flash_log_count(); ++i) {
        LogRecord r;
        if (!flash_log_get(i,&r)) return EXIT_FAILURE;
    }
    fprintf(stderr,"Verified %lu stored records\n",(unsigned long)flash_log_count());
    return flash_log_count()==LOG_CAPACITY && !fault ? EXIT_SUCCESS : EXIT_FAILURE;
}
