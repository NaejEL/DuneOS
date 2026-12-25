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
#include "duneos/usb_boot_mode.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "soc/efuse_reg.h"
#include "soc/efuse_struct.h"
#include "soc/lp_system_reg.h"
#include "soc/lp_system_struct.h"
#include "soc/lp_wdt_reg.h"
#include "soc/usb_wrap_struct.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/io_mux_reg.h"
#include "soc/io_mux_struct.h"
#include "hal/gpio_ll.h"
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

static bool phys_swapped(void)
{
    return LP_SYS.usb_ctrl.sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel;
}

bool duneos_hal_usb_pin_shared(int gpio)
{
    return duneos_usb_pin_needs_raw(phys_swapped(), gpio);
}

/* gpio_ll_func_sel() would clear the pad-enable bit of a controller: write the mux field alone. */
static void pin_as_gpio(int gpio)
{
    IO_MUX.gpio[gpio].mcu_sel = PIN_FUNC_GPIO;
}

void duneos_hal_usb_pin_raw_pull(int gpio, int pull)
{
    /* gpio_ll_pullup_dis() sets the OTG controller's pull-up override: never go through it. */
    IO_MUX.gpio[gpio].fun_wpu = pull == 1;
    IO_MUX.gpio[gpio].fun_wpd = pull == 2;
}

void duneos_hal_usb_pin_raw_input(int gpio, int pull)
{
    pin_as_gpio(gpio);
    duneos_hal_usb_pin_raw_pull(gpio, pull);
    gpio_ll_output_disable(&GPIO, gpio);
    gpio_ll_input_enable(&GPIO, gpio);
}

void duneos_hal_usb_pin_raw_output(int gpio)
{
    pin_as_gpio(gpio);
    duneos_hal_usb_pin_raw_pull(gpio, 0);
    gpio_ll_input_disable(&GPIO, gpio);
    gpio_ll_output_enable(&GPIO, gpio);
}

void duneos_hal_usb_pin_raw_release(int gpio, int pull)
{
    gpio_ll_set_output_signal_matrix_source(&GPIO, gpio, SIG_GPIO_OUT_IDX, false);
    duneos_hal_usb_pin_raw_input(gpio, pull);
}

void duneos_hal_usb_pin_raw_out_signal(int gpio, uint32_t signal)
{
    pin_as_gpio(gpio);
    gpio_ll_set_output_signal_matrix_source(&GPIO, gpio, signal, false);
    gpio_ll_output_enable(&GPIO, gpio);
}

void duneos_hal_usb_pin_raw_in_signal(int gpio, uint32_t signal)
{
    pin_as_gpio(gpio);
    gpio_ll_input_enable(&GPIO, gpio);
    gpio_ll_set_input_signal_matrix_source(&GPIO, signal, gpio, false);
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
 * registers, once a second, kept only when they changed, in memory a reset leaves alone.
 * The first records are never overwritten (the enumeration), the others wrap (the last
 * seconds). Read back in mode B.
 */
#define DWC2_FS_BASE 0x50040000u
#define DIAG_NREG    36
#define DIAG_RECS    48
#define DIAG_KEEP    16
#define DIAG_MAGIC   0xD1A60C10u

typedef struct {
    uint32_t t_ms;
    uint32_t v[DIAG_NREG];
} diag_rec_t;

static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    uint32_t count;
    uint32_t pending_ms;
    uint32_t pending_flag;
    uint32_t mounts;
    uint32_t umounts;
    uint32_t t_mount_ms;
    uint32_t t_umount_ms;
    uint32_t sof_samples;
    uint32_t prev_dsts;
    uint32_t prev_mounted;
    diag_rec_t rec[DIAG_RECS];
} s_diag;

/* Fields 0-2 and 3-6 are not registers; the rest are the DWC2's, then the pads'. cmp is the
 * part of a field that decides whether a sample is worth keeping: the frame number and the
 * SOF bit move every millisecond and are recorded, not compared. */
static const struct {
    const char *name;
    uint32_t off;
    uint32_t cmp;
} s_diag_regs[] = {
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
#define DIAG_NDWC2   (sizeof(s_diag_regs) / sizeof(s_diag_regs[0]))
/* v[0..12]: mounted, mounts, unmounts, last mount ms, last unmount ms, LP usb_ctrl, USJ conf0,
 * USB_WRAP otg_conf, IO_MUX 24-27, samples whose frame number moved */
#define DIAG_NHEAD   13
_Static_assert(DIAG_NHEAD + 23 == DIAG_NREG, "DIAG_NREG follows the tables");
static const char *const s_diag_head[DIAG_NHEAD] = {
    "MOUNTED", "MOUNTS", "UMOUNTS", "TMOUNT", "TUMOUNT", "LPUSB", "JTAGC0", "OTGCONF",
    "MUX24", "MUX25", "MUX26", "MUX27", "SOFSMP",
};

static inline uint32_t dwc2_rd(uint32_t off)
{
    return *(volatile uint32_t *)(DWC2_FS_BASE + off);
}

static uint32_t diag_cmp_mask(unsigned i)
{
    if (i == DIAG_NHEAD - 1)
        return 0;
    return i < DIAG_NHEAD ? ~0u : s_diag_regs[i - DIAG_NHEAD].cmp;
}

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

void duneos_hal_usb_diag_reset(void)
{
    memset(&s_diag, 0, sizeof(s_diag));
    s_diag.magic = DIAG_MAGIC;
}

void duneos_hal_usb_diag_sample(uint32_t t_ms, bool mounted)
{
    if (s_diag.magic != DIAG_MAGIC)
        duneos_hal_usb_diag_reset();

    /* Set before the first register read: a bus that never answers leaves it behind. */
    s_diag.pending_ms = t_ms;
    s_diag.pending_flag = 1;

    diag_rec_t now = { .t_ms = t_ms };
    now.v[5] = LP_SYS.usb_ctrl.val;
    now.v[6] = USB_SERIAL_JTAG.conf0.val;
    now.v[7] = USB_WRAP.otg_conf.val;
    for (unsigned i = 0; i < 4; i++)
        now.v[8 + i] = *(volatile uint32_t *)&IO_MUX.gpio[24 + i];
    for (unsigned i = 0; i < DIAG_NDWC2; i++)
        now.v[DIAG_NHEAD + i] = dwc2_rd(s_diag_regs[i].off);

    s_diag.pending_flag = 0;

    if (mounted != (s_diag.prev_mounted != 0)) {
        if (mounted) {
            s_diag.mounts++;
            s_diag.t_mount_ms = t_ms;
        } else {
            s_diag.umounts++;
            s_diag.t_umount_ms = t_ms;
        }
        s_diag.prev_mounted = mounted;
    }
    uint32_t dsts = now.v[DIAG_NHEAD + 8] & 0x003FFF00u;
    if (s_diag.count != 0 && dsts != s_diag.prev_dsts)
        s_diag.sof_samples++;
    s_diag.prev_dsts = dsts;
    now.v[0] = mounted ? 1u : 0u;
    now.v[1] = s_diag.mounts;
    now.v[2] = s_diag.umounts;
    now.v[3] = s_diag.t_mount_ms;
    now.v[4] = s_diag.t_umount_ms;
    now.v[12] = s_diag.sof_samples;

    bool changed = s_diag.count == 0;
    if (!changed) {
        const diag_rec_t *last = rec_at(ring_kept(s_diag.count, DIAG_RECS) - 1);
        for (unsigned i = 0; i < DIAG_NREG && !changed; i++)
            changed = ((last->v[i] ^ now.v[i]) & diag_cmp_mask(i)) != 0;
        changed = changed || t_ms - last->t_ms >= 15000u;
    }
    if (changed) {
        s_diag.rec[ring_slot(s_diag.count, DIAG_KEEP, DIAG_RECS)] = now;
        s_diag.count++;
    }
}

bool duneos_hal_usb_diag_valid(void)
{
    return s_diag.magic == DIAG_MAGIC &&
           (s_diag.count > 0 || s_diag.pending_flag);
}

static int fmt_rec(const diag_rec_t *r, const diag_rec_t *prev, char *buf, size_t size)
{
    int len = snprintf(buf, size, "%s t=%ums", prev ? "chg" : "all", (unsigned)r->t_ms);
    for (unsigned i = 0; i < DIAG_NREG && len > 0 && (size_t)len < size; i++) {
        if (prev && prev->v[i] == r->v[i])
            continue;
        const char *name = i < DIAG_NHEAD ? s_diag_head[i] : s_diag_regs[i - DIAG_NHEAD].name;
        len += snprintf(buf + len, size - len, " %s=%x", name, (unsigned)r->v[i]);
    }
    return len;
}

#define DIAG_DIFFS    10

/*
 * Lines of the report, in order: the first record whole, the last changes, the last record
 * whole. A line can be long: the caller cuts it. Times count from the start of the
 * commissioning timer.
 */
bool duneos_hal_usb_diag_line(uint32_t n, char *buf, size_t size)
{
    uint32_t kept = ring_kept(s_diag.count, DIAG_RECS);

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
    return false;
}

#endif /* CONFIG_DUNEOS_USB_COMMISSION */

#endif /* DUNEOS_USB_OTG_PHY */
