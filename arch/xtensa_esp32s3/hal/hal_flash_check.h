#pragma once

/*
 * The first runs of hal_flash.c on a board, never a shipped image; included by it.
 *
 * DUNEOS_FLASH_READ_ONLY=1 in the environment of the configure: a kernel that writes nothing to its
 * flash, and compares what the caches show of it with what commands read.
 *
 * DUNEOS_FLASH_READ_ONLY=scratch: the same, but for one sector nobody uses, that of the partition
 * `phy_init`, and only when it is blank. It is written, read and erased while the other core keeps
 * its lines in the cache, then left blank; the rest of the chip must have the sum it had.
 *
 * A verdict is all it says: what is in the flash is the owner's.
 */

#ifdef LL_FLASH_NO_WINDOW
#error "The check compares windows: a board only, not the emulator"
#endif

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "esp_rom_crc.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"
#ifdef LL_FLASH_PART
#include "duneos/hal_time.h"
#endif

/* Each verdict goes to the log and to /run/flash-check: by the time a shell answers, the log's ring
 * may have dropped the start of the boot. */
#define FLASH_VERDICT_PATH "/run/flash-check"
static char   s_verdict[1536];
static size_t s_verdict_n;

/* A line that does not fit is left out of the file: the last byte stays 0. */
#define FLASH_SAY(...) do {                                                                        \
    const size_t room_ = sizeof s_verdict - 1 - s_verdict_n;                                       \
    int len_ = snprintf(s_verdict + s_verdict_n, room_, __VA_ARGS__);                              \
    klog_w(TAG, "%s", s_verdict + s_verdict_n);                                                    \
    if (len_ > 0 && (size_t)len_ < room_) {                                                        \
        s_verdict_n += (size_t)len_;                                                               \
        s_verdict[s_verdict_n++] = '\n';                                                           \
    }                                                                                              \
} while (0)

/* /run is mounted later in the boot. */
static void flash_publish(void *arg)
{
    (void)arg;
    for (int i = 0; i < 120; i++) {
        osal_delay_ms(500);
        int fd = open(FLASH_VERDICT_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) continue;
        ssize_t w = write(fd, s_verdict, s_verdict_n);
        close(fd);
        if (w == (ssize_t)s_verdict_n) break;
    }
    osal_task_delete(NULL);
}

#if CONFIG_IDF_TARGET_ESP32S3
/* Before app_main: the connector goes to the USB serial/JTAG port, which answers the PC without any
 * code. A warm reset leaves it with the OTG port, silent until the kernel's USB driver starts, so a
 * check that hangs would leave the board out of the PC's reach. */
static void __attribute__((constructor)) flash_check_usb(void)
{
    REG_CLR_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL);
}
#endif

extern esp_err_t __real_esp_flash_read(esp_flash_t *chip, void *buf, uint32_t at, uint32_t n);

typedef struct {
    const uint8_t *map;
    uint32_t       size, sum;
    volatile bool  gone;
} flash_summer_t;

static uint32_t flash_sum_of(const uint8_t *p, uint32_t n)
{
    uint32_t sum = 0;
    for (uint32_t off = 0; off < n; off += DUNEOS_NOR_SECTOR) {
        sum = esp_rom_crc32_le(sum, p + off, DUNEOS_NOR_SECTOR);
        if (off % (64 * DUNEOS_NOR_SECTOR) == 0) osal_delay_ms(1);
    }
    return sum;
}

static void flash_summer(void *arg)
{
    flash_summer_t *s = arg;
    s->sum = flash_sum_of(s->map, s->size);
    s->gone = true;
    osal_task_delete(NULL);
}

#ifdef LL_FLASH_PART
/* What a read costs, by each way, in tenths of a microsecond. */
static void flash_read_times(const struct duneos_hal_flash *f, uint8_t *b)
{
    enum { TIMES = 200 };
    static const uint32_t sizes[] = { 64, 256, 1024 };
    for (unsigned k = 0; k < 3; k++) {
        const uint32_t n = sizes[k];
        uint32_t spent[3] = { 0 }, longest = 0;
        for (unsigned i = 0; i < TIMES; i++) {
            const uint32_t off = i * 1024u;
            uint64_t t0 = duneos_hal_monotonic_us();
            (void)ll_flash_command_read(f->at + off, b, n);
            uint64_t t1 = duneos_hal_monotonic_us();
            if (off + n <= f->shown) memcpy(b, f->map + off, n);
            uint64_t t2 = duneos_hal_monotonic_us();
#ifdef FLASH_COMPARE_IDF
            (void)__real_esp_flash_read(NULL, b, f->at + off, n);
#endif
            uint64_t t3 = duneos_hal_monotonic_us();
            spent[0] += (uint32_t)(t1 - t0), spent[1] += (uint32_t)(t2 - t1), spent[2] += (uint32_t)(t3 - t2);
            if (t1 - t0 > longest) longest = (uint32_t)(t1 - t0);
        }
        FLASH_SAY("a read of %u bytes, tenths of a us, mean of %u: by our commands %u on %u lines (longest %u), by the "
                  "window %u, by ESP-IDF's driver %u", (unsigned)n, TIMES, (unsigned)(spent[0] * 10u / TIMES), (unsigned)ll_flash_lines,
                  (unsigned)(longest * 10u), (unsigned)(spent[1] * 10u / TIMES), (unsigned)(spent[2] * 10u / TIMES));
    }
}

/* Every partition of the table, the kernel's too, before anything is mounted: with our commands and with
 * ESP-IDF's driver, and what the window shows of it on each core, emptied caches first. */
static void flash_windows(void)
{
    uint8_t *b = osal_mem_alloc(DUNEOS_NOR_SECTOR, OSAL_MEM_INTERNAL);
    static flash_summer_t other;
    for (unsigned k = 0; b && k < s_table->count; k++) {
        const struct duneos_hal_flash *f = &s_part[k];
        unsigned failed = 0, ours = 0, idf = 0, sectors = f->size / DUNEOS_NOR_SECTOR;
        uint32_t sum = 0;
        for (uint32_t i = 0; i < sectors; i++) {
            const uint32_t off = i * DUNEOS_NOR_SECTOR;
            failed += by_commands(f->at + off, b, DUNEOS_NOR_SECTOR) != 0;
            const uint32_t crc = esp_rom_crc32_le(0, b, DUNEOS_NOR_SECTOR);
            if (off < f->shown) {
                sum = esp_rom_crc32_le(sum, b, DUNEOS_NOR_SECTOR);
                ours += memcmp(b, f->map + off, DUNEOS_NOR_SECTOR) != 0;
            }
#ifdef FLASH_COMPARE_IDF
            failed += __real_esp_flash_read(NULL, b, f->at + off, DUNEOS_NOR_SECTOR) != ESP_OK;
            idf += esp_rom_crc32_le(0, b, DUNEOS_NOR_SECTOR) != crc;
#else
            (void)crc;
#endif
            if (i % 16 == 0) osal_delay_ms(1);
        }
        FLASH_SAY("'%s': %u sectors; our commands against ESP-IDF's driver %u differ; %u reads failed", f->label,
                  sectors, idf, failed);
        if (f->shown == 0) continue;
        bool same[2] = { false, false };
        for (int core = 0; core < 2; core++) {
            ll_flash_forget(f->map, f->shown);
            other = (flash_summer_t){ .map = f->map, .size = f->shown };
            const osal_task_config_t cfg = { .name = "flash_sum", .func = flash_summer, .arg = &other,
                                             .stack_size = 3072, .priority = 5, .core_id = core };
            if (osal_task_create(&cfg, NULL) != 0) continue;
            while (!other.gone) osal_delay_ms(1);
            same[core] = other.sum == sum;
        }
        FLASH_SAY("window on '%s', %u KB: %u sectors differ from our commands; its sum on core 0 %s, on core 1 %s",
                  f->label, (unsigned)(f->shown / 1024u), ours, same[0] ? "right" : "WRONG", same[1] ? "right" : "WRONG");
        flash_read_times(f, b);
    }
    osal_mem_free(b);
}
#else
/* Every partition of the table, the kernel's too, before anything is mounted: through the window on
 * each core, with our commands, and with ESP-IDF's driver, which only FreeRTOS builds still start.
 * The caches are emptied of the window before each core reads it. */
static void flash_windows(void)
{
    uint8_t *b = osal_mem_alloc(DUNEOS_NOR_SECTOR, OSAL_MEM_INTERNAL);
    static flash_summer_t other;
    for (unsigned k = 0; b && k < s_table->count; k++) {
        struct duneos_hal_flash *f = &s_part[k];
        if (window(f) != 0) continue;
        unsigned failed = 0, ours = 0, idf = 0, sectors = f->size / DUNEOS_NOR_SECTOR;
        uint32_t sum = 0;
        for (uint32_t i = 0; i < sectors; i++) {
            const uint32_t off = i * DUNEOS_NOR_SECTOR;
            for (uint32_t at = 0; at < DUNEOS_NOR_SECTOR; at += 1024)
                failed += ll_flash_command_read(f->at + off + at, b + at, 1024) != 0;
            sum = esp_rom_crc32_le(sum, b, DUNEOS_NOR_SECTOR);
            ours += memcmp(b, f->map + off, DUNEOS_NOR_SECTOR) != 0;
#ifdef FLASH_COMPARE_IDF
            failed += __real_esp_flash_read(NULL, b, f->at + off, DUNEOS_NOR_SECTOR) != ESP_OK;
            idf += memcmp(b, f->map + off, DUNEOS_NOR_SECTOR) != 0;
#endif
            if (i % 16 == 0) osal_delay_ms(1);
        }
        bool same[2] = { false, false };
        for (int core = 0; core < 2; core++) {
            ll_flash_forget(f->map, f->size);
            other = (flash_summer_t){ .map = f->map, .size = f->size };
            const osal_task_config_t cfg = { .name = "flash_sum", .func = flash_summer, .arg = &other,
                                             .stack_size = 3072, .priority = 5, .core_id = core };
            if (osal_task_create(&cfg, NULL) != 0) continue;
            while (!other.gone) osal_delay_ms(1);
            same[core] = other.sum == sum;
        }
        FLASH_SAY("'%s': %u sectors; window against our commands %u differ, against ESP-IDF's driver %u; whole sum on "
               "core 0 %s, on core 1 %s; %u reads failed", f->label, sectors, ours, idf, same[0] ? "right" : "WRONG",
               same[1] ? "right" : "WRONG", failed);
    }
    osal_mem_free(b);
}
#endif

#ifdef FLASH_SCRATCH
typedef struct {
    const uint8_t *map;
    volatile bool  stop, gone;
    volatile uint32_t rounds;
} flash_reader_t;

/* On the other core: the sector's lines are in the cache each time it changes. */
static void flash_reader(void *arg)
{
    flash_reader_t *r = arg;
    while (!r->stop) {
        volatile uint32_t sum = 0;
        for (unsigned i = 0; i < DUNEOS_NOR_SECTOR; i += 4) sum += *(const volatile uint32_t *)(r->map + i);
        r->rounds++;
        if (r->rounds % 256 == 0) osal_delay_ms(1);
    }
    r->gone = true;
    osal_task_delete(NULL);
}

/* The whole chip but `skip`. */
#ifdef LL_FLASH_PART
static uint32_t flash_sum(uint8_t *b, uint32_t bytes, uint32_t skip)
{
    uint32_t sum = 0;
    for (uint32_t at = 0; at < bytes; at += 1024) {
        if (at - at % DUNEOS_NOR_SECTOR == skip) continue;
        if (by_commands(at, b, 1024) != 0) sum++;
        sum = esp_rom_crc32_le(sum, b, 1024);
        if (at % (64 * 1024) == 0) osal_delay_ms(1);
    }
    return sum;
}
#else
static uint32_t flash_sum(const uint8_t *chip, uint32_t bytes, uint32_t skip)
{
    uint32_t sum = 0;
    for (uint32_t at = 0; at < bytes; at += DUNEOS_NOR_SECTOR) {
        if (at != skip) sum = esp_rom_crc32_le(sum, chip + at, DUNEOS_NOR_SECTOR);
        if (at % (64 * DUNEOS_NOR_SECTOR) == 0) osal_delay_ms(1);
    }
    return sum;
}
#endif

static bool flash_is(const uint8_t *p, const uint8_t *want, size_t n)     /* want NULL: blank */
{
    for (size_t i = 0; i < n; i++) if (p[i] != (want ? want[i] : 0xFF)) return false;
    return true;
}
#endif

static void flash_scratch(void)
{
#ifdef FLASH_SCRATCH
    uint32_t bytes = 0;
    struct duneos_hal_flash *f = NULL;
    for (unsigned i = 0; i < s_table->count; i++) {
        if (strcmp(s_part[i].label, "phy_init") == 0 && s_part[i].size == DUNEOS_NOR_SECTOR) f = &s_part[i];
        if (s_part[i].at + s_part[i].size > bytes) bytes = s_part[i].at + s_part[i].size;
    }
#ifdef LL_FLASH_PART
    uint8_t *chip = osal_mem_alloc(1024, OSAL_MEM_INTERNAL);
    if (!f || !chip || ll_flash_map_part(f->at, f->size, &f->map, &f->shown) != 0 || f->shown != f->size) {
#else
    const uint8_t *chip;
    if (!f || window(f) != 0 || ll_flash_map(0, bytes, &chip) != 0) {
#endif
        FLASH_SAY("scratch: no sector to write in");
        return;
    }
    if (!flash_is(f->map, NULL, f->size)) {
        FLASH_SAY("scratch: phy_init is not blank, nothing written");
        return;
    }
    uint8_t *a = osal_mem_alloc(1024, OSAL_MEM_INTERNAL);
    static flash_reader_t r;
    r.map = f->map;
    const osal_task_config_t cfg = { .name = "flash_reader", .func = flash_reader, .arg = &r, .stack_size = 3072,
                                     .priority = 5, .core_id = 1 };
    if (!a || osal_task_create(&cfg, NULL) != 0) {
        FLASH_SAY("scratch: no memory");
        return;
    }
    uint32_t before = flash_sum(chip, bytes, f->at);
    unsigned failed = 0, stale_map = 0, stale_read = 0, outside = 0, rounds = 0;
    s_writable = (duneos_nor_writable_t){ { f->at }, { f->at + f->size }, 1 };
    for (; rounds < 40; rounds++) {
        /* Lengths and places of every kind: across pages, unaligned, one byte. */
        uint32_t off = rounds * 97u % 3000u, n = rounds % 5 == 0 ? 1 : 1 + rounds * 211u % 1024u;
        for (uint32_t i = 0; i < n; i++) a[i] = (uint8_t)(i * 7u + rounds);
        failed += write_at(f->at + off, a, n) != 0;
        forget(f->at + off, n);
        stale_map += !flash_is(f->map + off, a, n);
        outside += !flash_is(f->map, NULL, off) || !flash_is(f->map + off + n, NULL, f->size - off - n);
        uint8_t back[16];
        uint32_t m = n < sizeof back ? n : sizeof back;
        stale_read += duneos_hal_flash_read(f, off, back, m) != 0 || memcmp(back, a, m) != 0;
        failed += erase_at(f->at, f->size) != 0;
        forget(f->at, f->size);
        stale_map += !flash_is(f->map, NULL, f->size);
        stale_read += duneos_hal_flash_read(f, off, back, m) != 0 || !flash_is(back, NULL, m);
    }
    s_writable.count = 0;
    r.stop = true;
    while (!r.gone) osal_delay_ms(1);
#ifndef LL_FLASH_PART
    ll_flash_forget(chip, bytes);     /* what the chip holds, not what was read before */
#endif
    uint32_t after = flash_sum(chip, bytes, f->at);
    FLASH_SAY("scratch: %u rounds of write, read, erase, read: %u failed, %u bytes out of place, %u old bytes in the "
           "window, %u by the call (all in rounds)", rounds, failed, outside, stale_map, stale_read);
    FLASH_SAY("scratch: the rest of the chip %s, the sector %s; the other core read it %u times meanwhile",
           before == after ? "is unchanged" : "CHANGED", flash_is(f->map, NULL, f->size) ? "is blank again" : "is NOT BLANK",
           (unsigned)r.rounds);
    osal_mem_free(a);
#endif
}

/* Once, at the first partition opened. */
static void flash_check(void)
{
    static bool done;
    if (done) return;
    done = true;
    FLASH_SAY("%u partitions, %u writable", s_table->count, s_writable.count);
    flash_windows();
    flash_scratch();
    const osal_task_config_t cfg = { .name = "flash_publish", .func = flash_publish, .stack_size = 4096, .priority = 2,
                                     .core_id = 0 };
    if (osal_task_create(&cfg, NULL) != 0) klog_w(TAG, "no memory to publish the verdict");
}
