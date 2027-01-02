/*
 * hal_flash.c — the flash of the ESP32-S3 and the ESP32: read through the caches, written with
 * nor_chip.h. What the ESP32's small window cannot show is read by commands (LL_FLASH_PART).
 *
 * A read through the caches takes no lock and stops nobody. A write stops both cores for one page or one sector at a
 * time, and the stop is also the lock between writers, whoever they are. ESP-IDF's code that
 * writes flash by itself (NVS) lands on the same functions, at the end of this file.
 */
#include "duneos/hal_flash.h"

#include <errno.h>
#include <string.h>

#include "duneos/klog.h"
#include "duneos/osal.h"
#ifdef LL_FLASH_HOST_TEST
#include "fake_chip.h"
#else
#include "ll_flash.h"
#endif

static const char *TAG = "duneos/flash";

struct duneos_hal_flash {
    const char    *label;
    const uint8_t *map;       /* NULL until the partition is opened */
    uint32_t       at;
    uint32_t       size;
#ifdef LL_FLASH_PART
    uint32_t       shown;     /* bytes of the partition's start that `map` gives */
#endif
};

#ifdef LL_FLASH_PART
#define SHOWN(f) ((f)->shown)
#define NONE_SHOWN , 0
#else
#define SHOWN(f) ((f)->size)
#define NONE_SHOWN
#endif

/* Set once, by the first call, before a second task exists: the root file system is mounted first. */
static struct duneos_hal_flash *s_part;
static duneos_nor_table_t      *s_table;
static duneos_nor_writable_t    s_writable;
static int                      s_state = 1;      /* 1: not read yet, then 0 or -errno */

static uint32_t LL_FLASH_IRAM chip_size(uint8_t id[3])
{
    ll_flash_saved_t saved;
    ll_flash_stop();
    ll_flash_save(&saved);
    uint32_t bytes = duneos_nor_identify(NULL, id);
    ll_flash_restore(&saved);
    ll_flash_start();
    return bytes;
}

#if CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
#include "duneos/diag_flash.h"

int duneos_diag_flash_id(void)
{
    uint8_t id[3];
    return chip_size(id) != 0 ? 0 : -EIO;
}
#endif

/* One page or less of `data`, or with none one sector erased. `data` in internal RAM. */
static int LL_FLASH_IRAM chip_write(uint32_t at, const void *data, uint32_t n)
{
    ll_flash_saved_t saved;
    ll_flash_stop();
    ll_flash_save(&saved);
    int rc = data ? duneos_nor_program(NULL, &s_writable, at, data, n) : duneos_nor_erase(NULL, &s_writable, at);
    if (rc == -ETIMEDOUT)
        ll_flash_lost();
    ll_flash_restore(&saved);
    ll_flash_start();
    return rc;
}

#ifdef LL_FLASH_PART
/* A chip whose quad bit is off answers on 4 lines, but not with its contents. The table, just read on one
 * line and full of different bytes, tells. */
static void read_on_more_lines(const uint8_t *table)
{
    const uint32_t lines = ll_flash_lines_of_the_caches();
    uint8_t again[NOR_BUS_MAX];
    ll_flash_lines = lines;
    for (uint32_t off = 0; lines > 1 && off < DUNEOS_NOR_TABLE_BYTES; off += sizeof again)
        if (ll_flash_command_read(LL_FLASH_TABLE_AT + off, again, sizeof again) != 0 ||
            memcmp(again, table + off, sizeof again) != 0) {
            ll_flash_lines = 1;
            klog_w(TAG, "reads on %u lines are wrong: commands read on one", (unsigned)lines);
            return;
        }
}
#endif

static int table_read(void)
{
    if (s_state <= 0)
        return s_state;
    uint8_t id[3] = { 0 };
    ll_flash_set_clock();
    uint32_t bytes = chip_size(id);
#ifdef LL_FLASH_PART
    uint8_t *raw = osal_mem_alloc(DUNEOS_NOR_TABLE_BYTES, OSAL_MEM_INTERNAL);
#else
    const uint8_t *raw = NULL;
#endif
    s_table = osal_mem_calloc(1, sizeof *s_table, OSAL_MEM_INTERNAL);
    int rc = !s_table ? -ENOMEM : bytes == 0 ? -ENODEV : 0;
#ifdef LL_FLASH_PART
    if (rc == 0) rc = raw ? ll_flash_command_read(LL_FLASH_TABLE_AT, raw, DUNEOS_NOR_TABLE_BYTES) : -ENOMEM;
#else
    if (rc == 0) rc = ll_flash_map(LL_FLASH_TABLE_AT, DUNEOS_NOR_TABLE_BYTES, &raw);
#endif
    if (rc == 0) rc = duneos_nor_table_parse(raw, LL_FLASH_TABLE_AT, bytes, ll_flash_md5, s_table);
#ifdef LL_FLASH_PART
    if (rc == 0) read_on_more_lines(raw);
    osal_mem_free(raw);
#endif
    if (rc == 0) {
        s_part = osal_mem_calloc(s_table->count, sizeof *s_part, OSAL_MEM_INTERNAL);
        if (!s_part) rc = -ENOMEM;
    }
    if (rc == 0) {
#ifndef FLASH_READ_ONLY
        duneos_nor_writable_from(s_table, &s_writable);
#else
        klog_w(TAG, "this kernel never writes to the flash (read-only build)");
#endif
        for (unsigned i = 0; i < s_table->count; i++)
            s_part[i] = (struct duneos_hal_flash){ s_table->part[i].label, NULL, s_table->part[i].at,
                                                   s_table->part[i].size NONE_SHOWN };
        klog_i(TAG, "chip %02x%02x%02x, %u KB, %u partitions, %u writable", id[0], id[1], id[2],
               (unsigned)(bytes / 1024u), s_table->count, s_writable.count);
    } else {
        klog_e(TAG, "chip %02x%02x%02x, partition table refused: %d", id[0], id[1], id[2], rc);
    }
    s_state = rc;
    return rc;
}

#if defined(LL_FLASH_NO_WINDOW) || defined(LL_FLASH_PART)
/* Both cores are stopped for each kilobyte. */
static int by_commands(uint32_t at, uint8_t *to, size_t n)
{
    uint8_t part[NOR_BUS_MAX];
    for (uint32_t c; n; at += c, to += c, n -= c) {
        c = n < 1024u ? n : 1024u;
        bool direct = ll_flash_ram(to, c);
        if (!direct && c > sizeof part)
            c = sizeof part;
        int rc = ll_flash_command_read(at, direct ? to : part, c);
        if (rc != 0)
            return rc;
        if (!direct)
            memcpy(to, part, c);
    }
    return 0;
}
#endif

#if defined(LL_FLASH_NO_WINDOW)
static int window(struct duneos_hal_flash *f)
{
    (void)f;
    return 0;
}

static int bytes_at(const struct duneos_hal_flash *f, uint32_t off, void *buf, size_t n)
{
    return by_commands(f->at + off, buf, n);
}
#elif defined(LL_FLASH_PART)
/* The window goes to the first partition opened, the root file system: every command is loaded from it
 * and almost nothing is written to it. A write to what the window shows empties the caches of both
 * cores, code included, so /data, which is written all the time, is better off outside it. An image is
 * filled from its start: when a partition does not fit, its start is the part in use. */
static int window(struct duneos_hal_flash *f)
{
    static bool given;
    if (given)
        return 0;
    given = true;
    if (ll_flash_map_part(f->at, f->size, &f->map, &f->shown) != 0)
        f->shown = 0;
    klog_i(TAG, "'%s': the first %u KB of %u through the caches, the other partitions by commands", f->label,
           (unsigned)(f->shown / 1024u), (unsigned)(f->size / 1024u));
    return 0;
}

static int bytes_at(const struct duneos_hal_flash *f, uint32_t off, void *buf, size_t n)
{
    uint32_t seen = off < f->shown ? f->shown - off : 0;
    if (seen > n)
        seen = n;
    if (seen)
        memcpy(buf, f->map + off, seen);
    return by_commands(f->at + off + seen, (uint8_t *)buf + seen, n - seen);
}
#else
/* The partition in the address space, for good. */
static int window(struct duneos_hal_flash *f)
{
    int rc = f->map ? 0 : ll_flash_map(f->at, f->size, &f->map);
    if (rc != 0)
        klog_e(TAG, "no address space for '%s' (%u KB): %d", f->label, (unsigned)(f->size / 1024u), rc);
    return rc;
}

static int bytes_at(const struct duneos_hal_flash *f, uint32_t off, void *buf, size_t n)
{
    memcpy(buf, f->map + off, n);
    return 0;
}
#endif

#ifdef FLASH_READ_ONLY
static int write_at(uint32_t at, const void *buf, size_t n);
static int erase_at(uint32_t at, size_t n);
static void forget(uint32_t at, uint32_t n);
#include "hal_flash_check.h"
#endif

const duneos_nor_table_t *duneos_hal_flash_table(void)
{
    return table_read() == 0 ? s_table : NULL;
}

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    int rc = table_read();
    if (rc != 0)
        return rc;
    const duneos_nor_part_t *p = duneos_nor_table_find(s_table, 1, label);
    if (!p)
        return -ENOENT;
    struct duneos_hal_flash *f = &s_part[p - s_table->part];
    if ((rc = window(f)) != 0)
        return rc;
#ifdef FLASH_READ_ONLY
    flash_check();
#endif
    *out = f;
    return 0;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *flash)
{
    return flash->size;
}

static bool inside(const duneos_hal_flash_t *f, uint32_t off, size_t n)
{
    return off <= f->size && n <= f->size - off;
}

int duneos_hal_flash_read(const duneos_hal_flash_t *flash, uint32_t off, void *buf, size_t n)
{
    if (!inside(flash, off, n))
        return -EINVAL;
    return bytes_at(flash, off, buf, n);
}

/* The caller's bytes are somewhere the stopped flash cannot be left from. */
static int __attribute__((noinline)) write_copied(uint32_t at, const uint8_t *p, uint32_t n)
{
    uint8_t page[NOR_BUS_MAX];
    for (uint32_t c; n; n -= c, p += c, at += c) {
        c = n < sizeof page ? n : sizeof page;
        memcpy(page, p, c);
        int rc = chip_write(at, page, c);
        if (rc != 0)
            return rc;
    }
    return 0;
}

static int write_at(uint32_t at, const void *buf, size_t n)
{
    const uint8_t *p = buf;
    while (n) {
        uint32_t c = DUNEOS_NOR_PAGE - at % DUNEOS_NOR_PAGE;
        if (c > n) c = n;
        int rc = ll_flash_ram(p, c) ? chip_write(at, p, c) : write_copied(at, p, c);
        if (rc != 0)
            return rc;
        at += c, p += c, n -= c;
    }
    return 0;
}

static int erase_at(uint32_t at, size_t n)
{
    if (at % DUNEOS_NOR_SECTOR || n % DUNEOS_NOR_SECTOR)
        return -EINVAL;
    for (; n; n -= DUNEOS_NOR_SECTOR, at += DUNEOS_NOR_SECTOR) {
        int rc = chip_write(at, NULL, 0);
        if (rc != 0)
            return rc;
    }
    return 0;
}

/* Every window over the range shows what the chip holds now. */
static void forget(uint32_t at, uint32_t n)
{
    for (unsigned i = 0; i < s_table->count; i++) {
        const struct duneos_hal_flash *f = &s_part[i];
        if (!f->map || at >= f->at + SHOWN(f) || f->at >= at + n)
            continue;
        uint32_t from = at > f->at ? at : f->at, to = at + n < f->at + SHOWN(f) ? at + n : f->at + SHOWN(f);
        ll_flash_forget(f->map + (from - f->at), to - from);
    }
}

int duneos_hal_flash_write(const duneos_hal_flash_t *flash, uint32_t off, const void *buf, size_t n)
{
    if (!inside(flash, off, n))
        return -EINVAL;
    int rc = write_at(flash->at + off, buf, n);
    forget(flash->at + off, n);
    return rc;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *flash, uint32_t off, size_t n)
{
    if (!inside(flash, off, n))
        return -EINVAL;
    int rc = erase_at(flash->at + off, n);
    forget(flash->at + off, n);
    return rc;
}

/* ---- ESP-IDF's own callers (NVS, esp_partition) ---------------------------- *
 * The linker sends them here (arch.cmake, --wrap). */

static esp_err_t to_esp(int rc)
{
    return rc == 0 ? ESP_OK : rc == -EPERM || rc == -EROFS ? ESP_ERR_NOT_ALLOWED
           : rc == -EINVAL ? ESP_ERR_INVALID_ARG : ESP_FAIL;
}

/* A range that leaves the partition it starts in is refused whole, before a byte: esp_partition_write and
 * esp_partition_erase_range answer the same. One that starts in no partition is the chip commands' to refuse. */
static int leaves(uint32_t at, uint32_t n)
{
    for (unsigned i = 0; i < s_table->count; i++) {
        const struct duneos_hal_flash *f = &s_part[i];
        if (at - f->at < f->size)
            return inside(f, at - f->at, n) ? 0 : -EINVAL;
    }
    return 0;
}

/* Of a partition only: nothing reads the bootloader or the table this way. */
esp_err_t __wrap_esp_flash_read(esp_flash_t *chip, void *buf, uint32_t at, uint32_t n)
{
    (void)chip;
    int rc = table_read();
    for (unsigned i = 0; rc == 0 && i < s_table->count; i++) {
        struct duneos_hal_flash *f = &s_part[i];
        if (at < f->at || !inside(f, at - f->at, n))
            continue;
#ifndef LL_FLASH_PART     /* the window is for the first partition the kernel opens */
        if ((rc = window(f)) == 0)
#endif
            rc = bytes_at(f, at - f->at, buf, n);
        return to_esp(rc);
    }
    return to_esp(rc ? rc : -EINVAL);
}

esp_err_t __wrap_esp_flash_write(esp_flash_t *chip, const void *buf, uint32_t at, uint32_t n)
{
    (void)chip;
    int rc = table_read();
    if (rc == 0 && (rc = leaves(at, n)) == 0) {
        rc = write_at(at, buf, n);
        forget(at, n);
    }
    return to_esp(rc);
}

esp_err_t __wrap_esp_flash_erase_region(esp_flash_t *chip, uint32_t at, uint32_t n)
{
    (void)chip;
    int rc = table_read();
    if (rc == 0 && (rc = leaves(at, n)) == 0) {
        rc = erase_at(at, n);
        forget(at, n);
    }
    return to_esp(rc);
}
