/*
 * hal_usb.c — the ESP32-P4's side of the shared USB connector (hal_usb.h).
 *
 * The connector in use is on PHY 0. By default USB-Serial-JTAG owns PHY 0 and the
 * full-speed OTG controller PHY 1; LP_SYS.usb_ctrl swaps them. That selector lives in the
 * low-power domain, so neither esp_restart() nor a core reset gives it back: the driver
 * calls duneos_hal_usb_phy_release() before every restart it asks for, and from an
 * esp_restart() shutdown handler for the callers that do not know about it.
 */

#include "board_config.h"

#ifdef DUNEOS_USB_OTG_PHY

#include "duneos/hal_usb.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "soc/efuse_reg.h"
#include "soc/efuse_struct.h"
#include "soc/lp_system_reg.h"
#include "soc/lp_system_struct.h"
#include "soc/lp_wdt_reg.h"
#include "soc/rtc.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_struct.h"

#define USB_PHY0_DM_GPIO   24
#define USB_PHY0_DP_GPIO   25

#define LPWDT_WKEY         0x50D83AA1u
#define LPWDT_STG_RESET_RTC 4u

static volatile uint32_t *retained_reg(duneos_hal_usb_ret_t word)
{
    return (volatile uint32_t *)(word == DUNEOS_HAL_USB_RET_MODE ? LP_SYSTEM_REG_LP_STORE11_REG
                                                                : LP_SYSTEM_REG_LP_STORE12_REG);
}

uint32_t duneos_hal_usb_retained_read(duneos_hal_usb_ret_t word)
{
    return *retained_reg(word);
}

void duneos_hal_usb_retained_write(duneos_hal_usb_ret_t word, uint32_t value)
{
    *retained_reg(word) = value;
}

void duneos_hal_usb_phy_take(void)
{
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 1;
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 1;

    /* USB-Serial-JTAG now sits on PHY 1 = GPIO26/27, which this board wires to /dev/uart1
     * and the RS-485 driver: its pad must not drive them. */
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 0;

    /* esp_hw_support's usb_phy.c raises the drive strength of GPIO26/27 only. */
    gpio_set_drive_capability(USB_PHY0_DM_GPIO, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(USB_PHY0_DP_GPIO, GPIO_DRIVE_CAP_3);
}

void duneos_hal_usb_phy_release(void)
{
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
}

bool duneos_hal_usb_efuse_phy_sel(void)
{
    return EFUSE.rd_repeat_data0.usb_phy_sel != 0;
}

bool duneos_hal_usb_jtag_pad_enabled(void)
{
    return USB_SERIAL_JTAG.conf0.usb_pad_enable != 0;
}

void duneos_hal_usb_core_reset(void)
{
    esp_rom_software_reset_system();
    for (;;) {
    }
}

/* kernel/duneos_kernel/src/liveness_guard.c reboots a stuck kernel path from this task. */
#define LIVENESS_TASK_NAME "duneos_live"

bool duneos_hal_usb_restart_is_fault(void)
{
    const char *name = pcTaskGetName(NULL);
    return name != NULL && strcmp(name, LIVENESS_TASK_NAME) == 0;
}

void duneos_hal_usb_lpwdt_arm(uint32_t timeout_ms)
{
    uint64_t ticks = (uint64_t)rtc_clk_slow_freq_get_hz() * timeout_ms / 1000u;
    /* Stage 0's hold register is multiplied in hardware by 2 << EFUSE_WDT_DELAY_SEL (what
     * lpwdt_ll_config_stage divides for): writing the plain tick count doubled the delay,
     * 60 s armed fired after 131 s. */
    ticks >>= 1 + REG_GET_FIELD(EFUSE_RD_REPEAT_DATA1_REG, EFUSE_WDT_DELAY_SEL);
    if (ticks > 0xFFFFFFFFu) ticks = 0xFFFFFFFFu;

    REG_WRITE(LP_WDT_WPROTECT_REG, LPWDT_WKEY);
    REG_WRITE(LP_WDT_CONFIG1_REG, (uint32_t)ticks);
    REG_WRITE(LP_WDT_CONFIG0_REG,
              LP_WDT_WDT_EN | (LPWDT_STG_RESET_RTC << LP_WDT_WDT_STG0_S) |
              (7u << LP_WDT_WDT_SYS_RESET_LENGTH_S) | (7u << LP_WDT_WDT_CPU_RESET_LENGTH_S));
    REG_WRITE(LP_WDT_FEED_REG, BIT(31));
    REG_WRITE(LP_WDT_WPROTECT_REG, 0);
}

void duneos_hal_usb_lpwdt_feed(void)
{
    REG_WRITE(LP_WDT_WPROTECT_REG, LPWDT_WKEY);
    REG_WRITE(LP_WDT_FEED_REG, BIT(31));
    REG_WRITE(LP_WDT_WPROTECT_REG, 0);
}

void duneos_hal_usb_lpwdt_disarm(void)
{
    REG_WRITE(LP_WDT_WPROTECT_REG, LPWDT_WKEY);
    REG_WRITE(LP_WDT_CONFIG0_REG, 0);
    REG_WRITE(LP_WDT_WPROTECT_REG, 0);
}

#ifdef CONFIG_DUNEOS_USB_COMMISSION

/*
 * The commissioning build's flight recorder: the OTG controller's and the PHY selector's
 * registers, once a second, kept only when they changed, and an event log fed by the
 * controller's interrupt and by every SETUP packet TinyUSB receives (request header only,
 * never data), in memory a reset leaves alone. The first records and events are never
 * overwritten (the enumeration), the others wrap (the last seconds). Read back in mode B.
 */
#define DWC2_FS_BASE 0x50040000u
#define DIAG_NREG    26
#define DIAG_RECS    48
#define DIAG_KEEP    16
#define DIAG_EVS     80
#define DIAG_EV_KEEP 56
#define DIAG_MAGIC   0xD1A60C0Eu

typedef struct {
    uint32_t t_ms;
    uint32_t v[DIAG_NREG];
} diag_rec_t;

typedef struct {
    uint32_t t_100us;
    uint32_t kind;
    uint32_t w[6];
} diag_ev_t;

#define EV_ISR   1u
#define EV_SETUP 2u

static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    uint32_t count;
    uint32_t pending_ms;
    uint32_t pending_flag;
    uint32_t ev_count;
    uint32_t isr_count;
    uint32_t setup_count;
    uint32_t last_isr_100us;
    uint32_t last_setup_100us;
    diag_rec_t rec[DIAG_RECS];
    diag_ev_t ev[DIAG_EVS];
} s_diag;

static const struct {
    const char *name;
    uint32_t off;
    uint32_t mask;
} s_diag_regs[DIAG_NREG - 3] = {
    { "GOTGCTL", 0x000, ~0u },   { "GAHBCFG", 0x008, ~0u },  { "GUSBCFG", 0x00C, ~0u },
    { "GRSTCTL", 0x010, ~0u },   { "GINTSTS", 0x014, ~(1u << 3) },
    { "GINTMSK", 0x018, ~0u },   { "DCFG", 0x800, ~0u },      { "DCTL", 0x804, ~0u },
    { "DSTS", 0x808, ~0x003FFF00u }, { "DAINT", 0x818, ~0u },
    { "I0CTL", 0x900, ~(1u << 16) }, { "I0INT", 0x908, ~0u },
    { "I0TSIZ", 0x910, ~0u },    { "I0DMA", 0x914, ~0u },
    { "O0CTL", 0xB00, ~(1u << 16) }, { "O0INT", 0xB08, ~0u },
    { "O0TSIZ", 0xB10, ~0u },    { "O0DMA", 0xB14, ~0u },
    { "I1CTL", 0x920, ~(1u << 16) }, { "O1CTL", 0xB20, ~(1u << 16) },
    { "I2CTL", 0x940, ~(1u << 16) }, { "O2CTL", 0xB40, ~(1u << 16) },
    { "PCGCCTL", 0xE00, ~0u },
};
static const char *const s_diag_head[3] = { "FLAGS", "LPUSB", "JTAGC0" };

static inline uint32_t dwc2_rd(uint32_t off)
{
    return *(volatile uint32_t *)(DWC2_FS_BASE + off);
}

static inline uint32_t now_100us(void)
{
    return (uint32_t)(esp_timer_get_time() / 100);
}

/* The absolute index of the i-th kept entry of a ring whose first `keep` entries never wrap. */
static uint32_t ring_abs(uint32_t count, uint32_t keep, uint32_t recs, uint32_t i)
{
    uint32_t first_wrapped = count > recs ? count - (recs - keep) : keep;
    return i < keep ? i : first_wrapped + (i - keep);
}

static uint32_t ring_slot(uint32_t n, uint32_t keep, uint32_t recs)
{
    return n < keep ? n : keep + (n - keep) % (recs - keep);
}

static uint32_t ring_kept(uint32_t count, uint32_t recs)
{
    return count < recs ? count : recs;
}

static const diag_rec_t *rec_at(uint32_t i)
{
    return &s_diag.rec[ring_slot(ring_abs(s_diag.count, DIAG_KEEP, DIAG_RECS, i), DIAG_KEEP, DIAG_RECS)];
}

static const diag_ev_t *ev_at(uint32_t i)
{
    return &s_diag.ev[ring_slot(ring_abs(s_diag.ev_count, DIAG_EV_KEEP, DIAG_EVS, i), DIAG_EV_KEEP, DIAG_EVS)];
}

static void ev_add(uint32_t kind, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4, uint32_t w5)
{
    if (s_diag.magic != DIAG_MAGIC)
        return;
    diag_ev_t *e = &s_diag.ev[ring_slot(s_diag.ev_count, DIAG_EV_KEEP, DIAG_EVS)];
    e->t_100us = now_100us();
    e->kind = kind;
    e->w[0] = w0; e->w[1] = w1; e->w[2] = w2; e->w[3] = w3; e->w[4] = w4; e->w[5] = w5;
    s_diag.ev_count++;
}

void duneos_hal_usb_diag_reset(void)
{
    memset(&s_diag, 0, sizeof(s_diag));
    s_diag.magic = DIAG_MAGIC;
}

void duneos_hal_usb_diag_sample(uint32_t t_ms, uint32_t flags)
{
    if (s_diag.magic != DIAG_MAGIC)
        duneos_hal_usb_diag_reset();

    /* Set before the first register read: a bus that never answers leaves it behind. */
    s_diag.pending_ms = t_ms;
    s_diag.pending_flag = 1;

    diag_rec_t now = { .t_ms = t_ms };
    now.v[0] = flags;
    now.v[1] = LP_SYS.usb_ctrl.val;
    now.v[2] = USB_SERIAL_JTAG.conf0.val;
    for (unsigned i = 0; i < DIAG_NREG - 3; i++)
        now.v[3 + i] = dwc2_rd(s_diag_regs[i].off) & s_diag_regs[i].mask;

    s_diag.pending_flag = 0;

    bool changed = s_diag.count == 0;
    if (!changed) {
        const diag_rec_t *last = rec_at(ring_kept(s_diag.count, DIAG_RECS) - 1);
        changed = memcmp(last->v, now.v, sizeof(now.v)) != 0 || t_ms - last->t_ms >= 15000u;
    }
    if (changed) {
        s_diag.rec[ring_slot(s_diag.count, DIAG_KEEP, DIAG_RECS)] = now;
        s_diag.count++;
    }
}

bool duneos_hal_usb_diag_valid(void)
{
    return s_diag.magic == DIAG_MAGIC &&
           (s_diag.count > 0 || s_diag.ev_count > 0 || s_diag.pending_flag);
}

static int fmt_rec(const diag_rec_t *r, const diag_rec_t *prev, char *buf, size_t size)
{
    int len = snprintf(buf, size, "%s t=%us", prev ? "chg" : "all", (unsigned)(r->t_ms / 1000u));
    for (unsigned i = 0; i < DIAG_NREG && len > 0 && (size_t)len < size; i++) {
        if (prev && prev->v[i] == r->v[i])
            continue;
        const char *name = i < 3 ? s_diag_head[i] : s_diag_regs[i - 3].name;
        len += snprintf(buf + len, size - len, " %s=%x", name, (unsigned)r->v[i]);
    }
    return len;
}

static int fmt_ev(const diag_ev_t *e, char *buf, size_t size)
{
    uint32_t t = e->t_100us;
    if (e->kind == EV_SETUP)
        return snprintf(buf, size,
                        "ev %u.%04us SETUP type=%02x req=%02x val=%04x idx=%04x len=%04x "
                        "O0DMA=%x O0TSIZ=%x O0CTL=%x I0DMA=%x",
                        (unsigned)(t / 10000), (unsigned)(t % 10000),
                        (unsigned)(e->w[0] & 0xFF), (unsigned)((e->w[0] >> 8) & 0xFF),
                        (unsigned)(e->w[0] >> 16), (unsigned)(e->w[1] & 0xFFFF),
                        (unsigned)(e->w[1] >> 16), (unsigned)e->w[2], (unsigned)e->w[3],
                        (unsigned)e->w[4], (unsigned)e->w[5]);
    return snprintf(buf, size, "ev %u.%04us IRQ GINTSTS=%x DAINT=%x O0INT=%x I0INT=%x O0DMA=%x O0CTL=%x",
                    (unsigned)(t / 10000), (unsigned)(t % 10000), (unsigned)e->w[0], (unsigned)e->w[1],
                    (unsigned)e->w[2], (unsigned)e->w[3], (unsigned)e->w[4], (unsigned)e->w[5]);
}

#define DIAG_DIFFS    10
#define DIAG_EV_HEAD  20
#define DIAG_EV_TAIL  12

/*
 * Lines of the report, in order: a summary, the first record whole, the last changes, the last
 * record whole, then the first and the last events. A line can be long: the caller cuts it.
 * Event times are on the boot clock (ms.tenths), record times count from the start of the
 * commissioning timer.
 */
bool duneos_hal_usb_diag_line(uint32_t n, char *buf, size_t size)
{
    uint32_t kept = ring_kept(s_diag.count, DIAG_RECS);
    uint32_t ekept = ring_kept(s_diag.ev_count, DIAG_EVS);

    if (n-- == 0) {
        snprintf(buf, size, "irq=%u setup=%u last_irq=%u.%04us last_setup=%u.%04us records=%u events=%u",
                 (unsigned)s_diag.isr_count, (unsigned)s_diag.setup_count,
                 (unsigned)(s_diag.last_isr_100us / 10000), (unsigned)(s_diag.last_isr_100us % 10000),
                 (unsigned)(s_diag.last_setup_100us / 10000), (unsigned)(s_diag.last_setup_100us % 10000),
                 (unsigned)s_diag.count, (unsigned)s_diag.ev_count);
        return true;
    }
    if (kept) {
        if (n-- == 0) {
            fmt_rec(rec_at(0), NULL, buf, size);
            return true;
        }
        uint32_t dfirst = kept > 2 + DIAG_DIFFS ? kept - 1 - DIAG_DIFFS : 1;
        uint32_t ndiff = kept > 2 ? kept - 1 - dfirst : 0;
        if (n < ndiff) {
            fmt_rec(rec_at(dfirst + n), rec_at(dfirst + n - 1), buf, size);
            return true;
        }
        n -= ndiff;
        if (kept > 1 && n-- == 0) {
            fmt_rec(rec_at(kept - 1), NULL, buf, size);
            return true;
        }
    }
    if (s_diag.pending_flag && n-- == 0) {
        snprintf(buf, size, "a register read never returned (started at t=%us)",
                 (unsigned)(s_diag.pending_ms / 1000u));
        return true;
    }
    uint32_t head = ekept < DIAG_EV_HEAD ? ekept : DIAG_EV_HEAD;
    uint32_t tail = ekept - head < DIAG_EV_TAIL ? ekept - head : DIAG_EV_TAIL;
    if (n < head) {
        fmt_ev(ev_at(n), buf, size);
        return true;
    }
    n -= head;
    if (n < tail) {
        fmt_ev(ev_at(ekept - tail + n), buf, size);
        return true;
    }
    return false;
}

void __real_dcd_int_handler(uint8_t rhport);
void __real_dcd_event_setup_received(uint8_t rhport, const uint8_t *setup, bool in_isr);

void __wrap_dcd_int_handler(uint8_t rhport)
{
    s_diag.isr_count++;
    s_diag.last_isr_100us = now_100us();
    ev_add(EV_ISR, dwc2_rd(0x014), dwc2_rd(0x818), dwc2_rd(0xB08), dwc2_rd(0x908), dwc2_rd(0xB14),
           dwc2_rd(0xB00));
    __real_dcd_int_handler(rhport);
}

static const uint8_t *s_setup_buf;

void __wrap_dcd_event_setup_received(uint8_t rhport, const uint8_t *setup, bool in_isr)
{
    uint32_t w0, w1;
    s_setup_buf = setup;
#ifdef CONFIG_DUNEOS_USB_DMA_CACHE_FIX
    esp_cache_msync((void *)setup, 64, ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_DIR_M2C);
#endif
    memcpy(&w0, setup, 4);
    memcpy(&w1, setup + 4, 4);
    s_diag.setup_count++;
    s_diag.last_setup_100us = now_100us();
    ev_add(EV_SETUP, w0, w1, dwc2_rd(0xB14), dwc2_rd(0xB10), dwc2_rd(0xB00), dwc2_rd(0x914));
    __real_dcd_event_setup_received(rhport, setup, in_isr);
}

#if defined(CONFIG_DUNEOS_USB_EP0_STATUS_FIX) || defined(CONFIG_DUNEOS_USB_DMA_CACHE_FIX)
bool __real_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes);

bool __wrap_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes)
{
#ifdef CONFIG_DUNEOS_USB_EP0_STATUS_FIX
    /* The EP0 OUT status stage is armed with no buffer, and TinyUSB 0.19 then loads DOEPDMA0
     * with 0: a SETUP arriving before the status packet is written to address 0. Arm it on the
     * setup buffer, as upstream does later (hathach/tinyusb#4333). */
    if (ep_addr == 0x00 && buffer == NULL && s_setup_buf != NULL)
        buffer = (uint8_t *)s_setup_buf;
#endif
#ifdef CONFIG_DUNEOS_USB_DMA_CACHE_FIX
    /* An OUT buffer is cleaned then invalidated before the controller may write it: a dirty
     * line evicted during the transfer would otherwise overwrite what it received. */
    if (!(ep_addr & 0x80) && buffer != NULL && total_bytes != 0) {
        size_t len = ((size_t)total_bytes + 63u) & ~(size_t)63u;
        esp_cache_msync(buffer, len,
                        ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                        ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
#endif
    return __real_dcd_edpt_xfer(rhport, ep_addr, buffer, total_bytes);
}
#endif

#endif /* CONFIG_DUNEOS_USB_COMMISSION */

#endif /* DUNEOS_USB_OTG_PHY */
