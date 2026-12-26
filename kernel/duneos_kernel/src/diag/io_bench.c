/*
 * What the SD card and the panel's bus deliver, in klog at boot. Only in a build that asks for it
 * (the kernel's CMakeLists.txt), never in a shipped image. It reads the card's raw sectors, writes
 * none and prints no content; on the panel's bus it clocks bytes with no chip select low, which no
 * device sees.
 */
#include "io_bench.h"

#include "duneos/hal_spi.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/sd_admin.h"
#include "duneos/sd_slot.h"
#include "duneos/vfs.h"
#include "board_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "duneos/bench";

#define CHUNK 4096u

static uint32_t kb_per_s(uint64_t bytes, uint64_t us)
{
    return us ? (uint32_t)(bytes * 1000000u / 1024u / us) : 0;
}

#if DUNEOS_HAS_SD
extern unsigned ll_spi_dbg, ll_spi_dbg_dma;

/* One boot sector read eight times in each way, after one read that is not counted: a way must not
 * owe its result to the way before it. Without a failure a read is one DMA transfer; nothing of
 * the card is printed. */
static void compare(duneos_sd_medium_t *m, uint8_t *buf)
{
    static const struct { uint8_t dbg; const char *name; } way[] = {
        { 1, "controller's buffer" }, { 0, "as shipped" }, { 2, "as shipped, channel 1" },
        { 4, "channel kept" }, { 4 | 2, "channel kept, channel 1" }, { 4 | 8, "channel kept, DMA reset" },
        { 4 | 16, "channel kept, controller reset" }, { 0, "as shipped again" },
    };
    uint8_t *ref = buf + 1024;
    ll_spi_dbg = 1;
    uint32_t lba = m->read(m, ref, 0, 1) == 0 ? sd_admin_mbr_first_lba(ref) : 0;
    (void)m->read(m, ref, lba, 1);
    for (unsigned w = 0; w < sizeof way / sizeof way[0]; w++) {
        ll_spi_dbg = way[w].dbg;
        (void)m->read(m, buf, lba, 1);
        ll_spi_dbg_dma = 0;
        unsigned failed = 0, wrong = 0;
        for (unsigned i = 0; i < 8; i++) {
            memset(buf, 0xA5, 512);
            if (m->read(m, buf, lba, 1) != 0) failed++;
            else if (memcmp(buf, ref, 512) != 0) wrong++;
        }
        klog_w(TAG, "sector %u, %s: of 8 reads %u failed, %u wrong, %u DMA transfers", (unsigned)lba, way[w].name,
               failed, wrong, ll_spi_dbg_dma);
    }
    ll_spi_dbg = 0;
}

static void card(uint8_t *buf)
{
    duneos_sd_medium_t *m = duneos_vfs_get_sd_card();
    if (!m) {
        int rc = duneos_sd_slot_open(false, &m);
        klog_w(TAG, "not mounted; card opened: %d", rc);
        if (rc != 0) return;
        compare(m, buf);
        duneos_sd_slot_close(m);
        return;
    }
    compare(m, buf);
    static const uint32_t sizes[] = { CHUNK / 512u, 2, 1 };
    for (unsigned s = 0; s < 3; s++) {
        bool in_a_row = s < 2;
        uint32_t count = s == 0 ? 512 : 256;
        uint64_t t0 = duneos_hal_monotonic_us(), worst = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint64_t t = duneos_hal_monotonic_us();
            uint32_t lba = in_a_row ? i * sizes[s] : (i * 7919u) % 65536u;
            if (m->read(m, buf, lba, sizes[s]) != 0) { klog_w(TAG, "read failed at %u", (unsigned)lba); return; }
            t = duneos_hal_monotonic_us() - t;
            if (t > worst) worst = t;
        }
        uint64_t us = duneos_hal_monotonic_us() - t0;
        klog_w(TAG, "card, %u B reads %s: %u KB/s, mean %u us, worst %u us", (unsigned)(sizes[s] * 512u),
               in_a_row ? "in a row" : "scattered", (unsigned)kb_per_s((uint64_t)count * sizes[s] * 512u, us),
               (unsigned)(us / count), (unsigned)worst);
    }
}
#endif

#if defined(DUNEOS_HAVE_DISPLAY) && defined(DUNEOS_DISPLAY_SPI_HOST)
static volatile uint32_t s_spins;
static volatile bool     s_spin;

static void spinner(void *arg)
{
    (void)arg;
    while (s_spin) s_spins++;
    osal_task_delete(NULL);
}

/* The CPU left to a task below while the frame goes out, against the same time with no frame. */
static uint32_t spins_during(uint64_t us)
{
    uint32_t n = s_spins;
    if (us) {
        uint64_t end = duneos_hal_monotonic_us() + us;
        while (duneos_hal_monotonic_us() < end) osal_delay_ms(2);
    }
    return s_spins - n;
}

static void frame(const uint8_t *buf)
{
    const duneos_hal_spi_bus_config_t cfg = {
        .bus_id = DUNEOS_DISPLAY_SPI_HOST, .mosi_pin = DUNEOS_DISPLAY_MOSI_PIN, .miso_pin = -1,
        .clk_pin = DUNEOS_DISPLAY_CLK_PIN,
    };
    const duneos_hal_spi_dev_config_t dc = { .cs_pin = -1, .mode = 0, .freq_hz = DUNEOS_DISPLAY_FREQ_HZ };
    duneos_hal_spi_t *bus = duneos_hal_spi_bus_init(&cfg);
    duneos_hal_spi_dev_t *dev = bus ? duneos_hal_spi_dev_add(bus, &dc) : NULL;
    if (!dev) { klog_w(TAG, "panel bus not available"); return; }

    osal_task_config_t t = { .name = "bench_spin", .func = spinner, .stack_size = 2048, .priority = 0,
                             .core_id = 0 };
    s_spin = true;
    bool spun = osal_task_create(&t, NULL) == 0;
    const uint32_t bytes = (uint32_t)DUNEOS_DISPLAY_WIDTH * DUNEOS_DISPLAY_HEIGHT * 2u;
    static const uint32_t sizes[] = { CHUNK, 640, 32 };
    for (unsigned s = 0; s < 3; s++) {
        uint32_t n0 = s_spins;
        uint64_t t0 = duneos_hal_monotonic_us();
        for (uint32_t done = 0; done < bytes; done += sizes[s])
            if (duneos_hal_spi_transfer(dev, buf, NULL, sizes[s]) != 0) { klog_w(TAG, "transfer failed"); break; }
        uint64_t us = duneos_hal_monotonic_us() - t0;
        uint32_t busy = s_spins - n0;
        uint32_t idle = spun ? spins_during(us) : 0;
        klog_w(TAG, "a frame of %u B, %u B at a time: %u us, %u %% of core 0 left", (unsigned)bytes,
               (unsigned)sizes[s], (unsigned)us, idle ? (unsigned)((uint64_t)busy * 100u / idle) : 0);
    }
    s_spin = false;
    duneos_hal_spi_dev_remove(dev);
    duneos_hal_spi_bus_deinit(bus);
}
#endif

void duneos_io_bench(void)
{
    uint8_t *buf = osal_mem_aligned_alloc(4, CHUNK, OSAL_MEM_DMA);
    if (!buf) { klog_w(TAG, "no memory"); return; }
#if DUNEOS_HAS_SD
    card(buf);
#endif
#if defined(DUNEOS_HAVE_DISPLAY) && defined(DUNEOS_DISPLAY_SPI_HOST)
    frame(buf);
#endif
    osal_mem_free(buf);
}
