// MB85RS4MTY 512 KB FRAM (U8), used as an append-only log. FRAM needs no erase and has no busy wait.
#include "flash_log.h"

#include <stddef.h>
#include <string.h>

#include "bus.h"
#include "hal.h"

#define CMD_READ     0x03
#define CMD_WRITE    0x02
#define CMD_WRITE_EN 0x06
#define CMD_READ_ID  0x9F
#define CMD_SLEEP    0xB9   // hibernate: the lowest-current mode. The stored data is kept (FRAM needs no power).

// Low power: the FRAM hibernates between uses (flash_sleep, called before the PIC sleeps). Any access wakes it
// first: selecting the chip wakes it, and it needs a short recovery time before the next command. 1 ms is a safe
// margin; check the recovery time (tREC) in the MB85RS4MTY datasheet.
static bool fram_asleep;
static void fram_wake(void) {
  if (!fram_asleep) return;
  fram_asleep = false;
  CS_FLASH(0);
  hal_delay_ms(1);
  CS_FLASH(1);
  hal_delay_ms(1);
}

void flash_sleep(void) {
#ifdef MPLAB_SIM_DEMO
  return;
#endif

  if (fram_asleep) return;
  CS_FLASH(0);
  spi_byte(CMD_SLEEP);
  CS_FLASH(1);
  fram_asleep = true;
}

// Memory map: the log, then two 32-byte copies of the settings (A, then B), then a marker showing the chip has
// been prepared.
#define SETTINGS_ADDR  (LOG_CAPACITY * 32UL)
#define SETTINGS_COPY(n) (SETTINGS_ADDR + 32UL * (n))
#define FORMAT_ADDR    (SETTINGS_ADDR + 64UL)
// 0x4B54: this layout. Settings stored by earlier firmware (0x4B53, a different layout) are not used: the box starts
// with the defaults, and p, z, l and o are sent again.
#define SETTINGS_MAGIC 0x4B54

// Format 2: records carry a checksum. A chip prepared for format 1 (no checksum) is prepared again, which erases it.
static const uint8_t FORMAT_MARK[4] = {'K', 'L', 'F', '2'};
#ifdef MPLAB_SIM_DEMO
static uint8_t demo_mem[LOG_CAPACITY * 32UL + 96UL];
static bool demo_initialized;
#endif
static uint32_t log_count;
static bool dropped_torn;

static void command(uint8_t cmd, uint32_t addr) {
  spi_byte(cmd);
  spi_byte((uint8_t)(addr >> 16));
  spi_byte((uint8_t)(addr >> 8));
  spi_byte((uint8_t)addr);
}

static void read_bytes(uint32_t addr, uint8_t *out, uint8_t n) {
#ifdef MPLAB_SIM_DEMO
  memcpy(out, demo_mem + addr, n);
  return;
#endif

  fram_wake();
  CS_FLASH(0);
  command(CMD_READ, addr);
  for (uint8_t i = 0; i < n; i++) out[i] = spi_byte(0);
  CS_FLASH(1);
}

static void write_enable(void) {
  fram_wake();
  CS_FLASH(0);
  spi_byte(CMD_WRITE_EN);
  CS_FLASH(1);
}

static void write_bytes(uint32_t addr, const uint8_t *data, uint8_t n) {
#ifdef MPLAB_SIM_DEMO
  memcpy(demo_mem + addr, data, n);
  return;
#endif

  write_enable();
  CS_FLASH(0);
  command(CMD_WRITE, addr);
  for (uint8_t i = 0; i < n; i++) spi_byte(data[i]);
  CS_FLASH(1);
}

// Every byte before the check field. offsetof, not sizeof - 2: a PC compiler pads the struct to 4 bytes, which
// would put the check field itself into the sum.
static uint16_t settings_check(const Settings *s) {
  const uint8_t *p = (const uint8_t *)s;
  uint16_t sum = 0x5A5A;
  for (uint8_t i = 0; i < offsetof(Settings, check); i++) sum = (uint16_t)(sum * 31U + p[i]);
  return sum;
}

// Which copy holds the newest settings, and its save number. The next save goes to the other copy.
static uint8_t settings_copy;
static uint16_t settings_seq;

static bool settings_read_copy(uint8_t n, Settings *s) {
  read_bytes(SETTINGS_COPY(n), (uint8_t *)s, sizeof(Settings));
  return s->magic == SETTINGS_MAGIC && s->check == settings_check(s);
}

// Loads the newer of the two good copies. A copy cut short by a power cut fails its check and is ignored, so the
// other (the settings as they were before that save) is used.
bool settings_load(Settings *s) {
  Settings b;
  bool a_ok = settings_read_copy(0, s), b_ok = settings_read_copy(1, &b);
  if (!a_ok && !b_ok) {
    settings_copy = 1;   // nothing good: the next save goes to copy A
    settings_seq = 0;
    return false;
  }
  // The save number wraps after 65,535 saves, so "newer" is a difference, not a plain comparison
  if (b_ok && (!a_ok || (int16_t)(uint16_t)(b.seq - s->seq) > 0)) {
    *s = b;
    settings_copy = 1;
  } else {
    settings_copy = 0;
  }
  settings_seq = s->seq;
  return true;
}

bool settings_save(const Settings *s) {
  Settings copy = *s, check;
  uint8_t n = (uint8_t)(settings_copy ^ 1);   // the older copy
  copy.magic = SETTINGS_MAGIC;
  copy.seq = (uint16_t)(settings_seq + 1);
  copy.check = settings_check(&copy);
  write_bytes(SETTINGS_COPY(n), (const uint8_t *)&copy, sizeof(copy));
  if (!settings_read_copy(n, &check) || memcmp(&check, &copy, sizeof(copy)) != 0) return false;
  settings_copy = n;   // only now is this the newest copy
  settings_seq = copy.seq;
  return true;
}

bool flash_present(void) {
#ifdef MPLAB_SIM_DEMO
  if (!demo_initialized) { memset(demo_mem, 0xFF, sizeof demo_mem); demo_initialized=true; }
  return true;
#endif

  fram_wake();
  CS_FLASH(0);
  spi_byte(CMD_READ_ID);
  uint8_t maker = spi_byte(0), continuation = spi_byte(0);
  spi_byte(0);
  spi_byte(0);
  CS_FLASH(1);
  return maker == 0x04 && continuation == 0x7F;   // Fujitsu; check against the datasheet
}

static bool slot_is_empty(uint32_t index) {
  uint8_t magic[2];
  read_bytes(index * sizeof(LogRecord), magic, 2);
  return magic[0] == 0xFF && magic[1] == 0xFF;
}

// CRC-16/CCITT-FALSE (polynomial 0x1021, start 0xFFFF) over every byte before the crc field. It catches any
// single damaged byte and almost every bigger error, which a simple sum can miss.
uint16_t flash_log_crc(const LogRecord *r) {
  const uint8_t *p = (const uint8_t *)r;
  uint16_t crc = 0xFFFF;
  for (uint8_t i = 0; i < offsetof(LogRecord, crc); i++) {
    crc ^= (uint16_t)p[i] << 8;
    for (uint8_t bit = 0; bit < 8; bit++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

void flash_log_begin(void) {
  uint32_t lo = 0, hi = LOG_CAPACITY;   // records are in order, so a binary search works
  LogRecord last;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    if (slot_is_empty(mid)) hi = mid;
    else lo = mid + 1;
  }
  log_count = lo;
  // A power cut part-way through writing a record leaves its first bytes (the magic) written and the rest old or
  // blank, so it looks like a record. If the last record fails its checksum, it is that half-written record: drop
  // it, and the next reading is written over it.
  dropped_torn = false;
  if (log_count > 0 && !flash_log_get(log_count - 1, &last)) {
    log_count--;
    dropped_torn = true;
  }
}

bool flash_log_dropped_torn(void) { return dropped_torn; }

uint32_t flash_log_count(void) { return log_count; }
bool flash_log_full(void) { return log_count >= LOG_CAPACITY; }

bool flash_log_append(const LogRecord *r) {
  uint32_t addr = log_count * sizeof(LogRecord);
  LogRecord rec = *r, check;
  rec.reserved = 0;
  rec.crc = flash_log_crc(&rec);
  write_bytes(addr, (const uint8_t *)&rec, sizeof(LogRecord));
  read_bytes(addr, (uint8_t *)&check, sizeof(check));
  if (memcmp(&check, &rec, sizeof(check)) != 0) return false;
  log_count++;
  return true;
}

bool flash_log_get(uint32_t index, LogRecord *r) {
  read_bytes(index * sizeof(LogRecord), (uint8_t *)r, sizeof(LogRecord));
  return r->magic == RECORD_MAGIC && r->crc == flash_log_crc(r);
}

// FRAM has no erase command, so "erased" means filled with 0xFF. Settings are left alone.
bool flash_log_erase(void) {
#ifdef MPLAB_SIM_DEMO
  memset(demo_mem, 0xFF, SETTINGS_ADDR);
  flash_log_begin();
  return log_count == 0;
#endif

  static const uint8_t BLANK = 0xFF;
  for (uint32_t addr = 0; addr < SETTINGS_ADDR; addr += 256) {
    write_enable();
    CS_FLASH(0);
    command(CMD_WRITE, addr);
    for (uint16_t i = 0; i < 256; i++) spi_byte(BLANK);
    CS_FLASH(1);
    app_idle();
  }
  flash_log_begin();
  return log_count == 0;
}

// A new FRAM holds unknown data, so it is prepared once. The marker is never rewritten, so a power cut
// during a settings save cannot cause a good log to be wiped.
bool flash_prepare_if_new(void) {
  uint8_t mark[4];
  read_bytes(FORMAT_ADDR, mark, 4);
  if (memcmp(mark, FORMAT_MARK, 4) == 0) return false;
  flash_log_erase();
  write_bytes(FORMAT_ADDR, FORMAT_MARK, 4);
  return true;
}
