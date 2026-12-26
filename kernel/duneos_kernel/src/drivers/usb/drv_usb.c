/*
 * drv_usb.c — the USB device: TinyUSB (third_party/tinyusb, unpatched) on the full-speed OTG
 * controller of the ESP32-S3 and the ESP32-P4, in two phases:
 *
 *   drv_usb_preinit()   first thing in duneos_vfs_init(), before any klog: controller, device task
 *                       and CDC, so that the boot log reaches the PC.
 *   drv_usb_register()  from vfs_dev.c after the SD mount: the card behind usb.msc. Until then the
 *                       host sees "no media".
 *
 * MTP (the default file transfer) is a class driver of its own, drv_usb_mtp.c. usb.msc replaces it
 * with the raw sectors and is exclusive: vfs.c keeps its FAT mount of /sd, and from the host's
 * first sector transfer until the bus is unconfigured, device-side SD commands are refused
 * (duneos_vfs_sd_set_host_probe).
 *
 * The chip is behind duneos/hal_usb.h, the RTOS behind tusb_osal.h.
 */

#include "duneos/hal_usb.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/mtp_identity.h"
#include "duneos/vfs.h"
#include "board_config.h"
#include "usb_desc.h"

#include "tusb.h"
#include "tusb_osal.h"

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
#include "drv_usb_msc_priv.h"
#endif

#ifdef CONFIG_DUNEOS_DRV_USB_MTP
#include "drv_usb_mtp_priv.h"
#define DEVICE_TASK_STACK DRV_USB_MTP_TASK_STACK
#else
#define DEVICE_TASK_STACK 4096
#endif

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
#include "drv_usb_cdc_priv.h"
#include "duneos/usb_boot_mode.h"
#ifdef DUNEOS_USB_OTG_PHY
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#endif

#include <errno.h>
#include <string.h>
#include <stdbool.h>

static const char *TAG = "duneos/usb";

/* The device task runs: false in mode B and after a failed start. */
static bool s_device_up;

/* -------------------------------------------------------------------------
 * Descriptors
 * ---------------------------------------------------------------------- */

_Static_assert(USB_EP0_SIZE == CFG_TUD_ENDPOINT0_SIZE && USB_DESC_DEVICE_LEN == sizeof(tusb_desc_device_t),
               "usb_desc.c agrees with TinyUSB");

static char s_serial[MTP_USB_SERIAL_SIZE] = MTP_USB_SERIAL;

#ifdef CONFIG_DUNEOS_DRV_USB_MTP
const char *drv_usb_serial(void)
{
    return s_serial;
}
#endif

const uint8_t *tud_descriptor_device_cb(void)
{
    return usb_desc_device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return usb_desc_configuration;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    return usb_desc_string(index, s_serial);
}

/* -------------------------------------------------------------------------
 * MSC ownership of the medium
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
static duneos_msc_host_t   s_host;
static volatile bool       s_storage_ready;

bool drv_usb_msc_storage_ready(void)
{
    return s_storage_ready;
}

void drv_usb_msc_host_event(duneos_msc_event_t ev)
{
    duneos_msc_host_event(&s_host, ev);
}

/* Q3: the medium is the host's from its first sector transfer until the bus is
 * unconfigured. A cable into a PC that never reads keeps /sd the board's. */
static bool host_has_the_medium(void)
{
    if (!tud_mounted()) {
        duneos_msc_host_event(&s_host, DUNEOS_MSC_EV_DETACH);
        return false;
    }
    return duneos_msc_host_owns(&s_host);
}

/* A replug with no device-side SD access in between never reaches the probe
 * above while unmounted, so the detach must also clear ownership here. */
void tud_umount_cb(void)
{
    duneos_msc_host_event(&s_host, DUNEOS_MSC_EV_DETACH);
}
#endif /* CONFIG_DUNEOS_DRV_USB_MSC */

/* -------------------------------------------------------------------------
 * The device task
 * ---------------------------------------------------------------------- */

static bool device_init(void)
{
    const tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL };
    return duneos_hal_usb_dwc2_usable() && tusb_init(0, &init) && duneos_hal_usb_otg_intr_on();
}

static void device_serve(void)
{
    tud_task();
}

static int device_start(void)
{
    duneos_hal_usb_otg_start();
    int rc = duneos_tusb_task_start(DEVICE_TASK_STACK, device_init, device_serve);
    if (rc != 0) duneos_hal_usb_otg_stop();
    s_device_up = rc == 0;
    return rc;
}

#ifdef CONFIG_DUNEOS_DRV_USB_CDC

/* -------------------------------------------------------------------------
 * The connector is shared with USB-Serial/JTAG
 *
 * Mode A is this device. Mode B leaves the PHY to USB-Serial/JTAG, where esptool resets the chip
 * by itself: `usbmode jtag` asks for it, and so do a start that fails and the crash guard, two
 * runs in a row that a fault ended within DUNEOS_USB_GUARD_SHORT_MS of the PHY being taken.
 * It lasts one boot.
 *
 * On the ESP32-P4 (DUNEOS_USB_OTG_PHY) the selector survives every software reset and the ROM
 * does not put it back, so each restart the driver asks for goes through drv_usb_restart():
 * detach, give PHY 0 back, reset.
 * ---------------------------------------------------------------------- */

#define DRV_USB_DETACH_US   150000

static int  s_mode_b_reason = DUNEOS_USB_REASON_USER;
static bool s_start_failed;

/* SD-WAKE-01: every reset that skips esp_restart() waits for the SD command in flight first. */
static void sd_quiesce_before_reset(void)
{
#if DUNEOS_HAS_SD
    duneos_vfs_sd_quiesce();
#endif
}

static void guard_clear(void)
{
    duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_GUARD, duneos_usb_guard_clear());
}

#if defined(CONFIG_DUNEOS_USB_COMMISSION) && defined(DUNEOS_USB_OTG_PHY)
/* esptool's `--after watchdog-reset` (dbt, after every flash on 303a:1001) gives the same
 * reset reason as the low-power watchdog fallback. This word tells them apart: set before the
 * fallback watchdog is armed, cleared once a host configured the bus and by every restart the
 * code asked for, so only a boot that never got a host finds it set. */
#define COMMISSION_ARMED_MAGIC 0xC0DE60A7u
static RTC_NOINIT_ATTR uint32_t s_commission_armed;
#endif

/* A restart the code asked for clears the crash guard; a fault path (the liveness checker)
 * keeps it armed, so a reboot loop within the window still reaches mode B. */
static void usb_restart(bool deliberate)
{
    sd_quiesce_before_reset();
    if (deliberate)
        guard_clear();
#ifdef DUNEOS_USB_OTG_PHY
#ifdef CONFIG_DUNEOS_USB_COMMISSION
    s_commission_armed = 0;
#endif
    if (s_device_up) {
        tud_disconnect();
        esp_rom_delay_us(DRV_USB_DETACH_US);
    }
    duneos_hal_usb_phy_release();
#endif
    duneos_hal_usb_core_reset();
}

static void drv_usb_restart(void)
{
    usb_restart(true);
}

/* Registered with esp_register_shutdown_handler(): esp_restart() runs it after the handlers
 * registered later. On the P4 it does not return, so esp_restart() never reaches its own
 * CPU-only reset, and the handlers registered before it (esp_timer's timekeeping sync) are
 * skipped. */
static void usb_shutdown_cb(void)
{
#ifdef DUNEOS_USB_OTG_PHY
    usb_restart(!duneos_hal_usb_restart_is_fault() && !duneos_liveness_guard_rebooting());
#else
    if (!duneos_liveness_guard_rebooting())
        guard_clear();
#endif
}

static void restart_in_mode_b(int reason)
{
    duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_MODE,
                                  duneos_usb_boot_encode_reason(DUNEOS_USB_BOOT_MODE_B, reason));
    drv_usb_restart();
}

static void guard_window_cb(void *arg)
{
    (void)arg;
    guard_clear();
}

#if defined(CONFIG_DUNEOS_USB_COMMISSION) && !defined(CONFIG_DUNEOS_USB_COMMISSION_NO_TIMER)
#include "duneos/hal_time.h"

static int64_t s_commission_start_us;

static uint32_t commission_elapsed_ms(void)
{
    return (uint32_t)((duneos_hal_monotonic_us() - s_commission_start_us) / 1000);
}

/* Once, a few seconds in, after the enumeration: UART1 on the connector's pads, with no wire. */
#if defined(DUNEOS_USB_OTG_PHY) && defined(DUNEOS_UART1_TX_PIN)
int drv_uart1_loop_proof(void);

static void uart1_proof(uint32_t elapsed_ms, bool configured)
{
    static bool done;
    if (done || elapsed_ms < 5000) return;
    done = true;
    klog_i(TAG, "UART1 loop proof: %d of 256 bytes read back with U1RXD routed to GPIO%d, "
                "RX pad restored (mounted=%d)",
           drv_uart1_loop_proof(), DUNEOS_UART1_TX_PIN, configured ? 1 : 0);
}
#endif

static void commission_cb(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = commission_elapsed_ms();
    bool configured = tud_mounted();
#ifdef DUNEOS_USB_OTG_PHY
    duneos_hal_usb_diag_sample(elapsed_ms, configured);
#ifdef DUNEOS_UART1_TX_PIN
    uart1_proof(elapsed_ms, configured);
#endif
    /* A configured host no longer disarms anything: the low-power watchdog is fed for as long
     * as this timer lives, and the connector goes back at the hold limit whatever happened. */
    if (configured)
        duneos_hal_usb_lpwdt_feed();
#endif
    if (duneos_usb_commission_decide(configured, elapsed_ms) == DUNEOS_USB_COMMISSION_FALLBACK ||
        duneos_usb_commission_hold_over(elapsed_ms))
        restart_in_mode_b(DUNEOS_USB_REASON_UNCONFIGURED);
}

#ifdef DUNEOS_USB_OTG_PHY
/* Every 2 ms for the first 3 s: the enumeration is over in a few hundred milliseconds. */
static void fast_sample_cb(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = commission_elapsed_ms();
    if (elapsed_ms < 3000 && s_device_up)
        duneos_hal_usb_diag_sample(elapsed_ms, tud_mounted());
}
#endif
#endif

/* The guards arm before the PHY changes hands. */
static void before_the_phy(void)
{
#ifdef DUNEOS_USB_OTG_PHY
    klog_i(TAG, "eFuse USB_PHY_SEL=%d", duneos_hal_usb_efuse_phy_sel() ? 1 : 0);
#endif

    uint32_t reg = duneos_hal_usb_retained_read(DUNEOS_HAL_USB_RET_GUARD);
    duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_GUARD, duneos_usb_guard_arm(reg));
    if (duneos_tusb_timer_start("usb_guard", DUNEOS_USB_GUARD_SHORT_MS, false, guard_window_cb) != 0)
        guard_clear();

#ifdef CONFIG_DUNEOS_USB_COMMISSION
#ifdef DUNEOS_USB_OTG_PHY
    s_commission_armed = COMMISSION_ARMED_MAGIC;
    duneos_hal_usb_diag_reset();
    duneos_hal_usb_lpwdt_arm(DUNEOS_USB_COMMISSION_WDT_MS);
#endif
#ifndef CONFIG_DUNEOS_USB_COMMISSION_NO_TIMER
    s_commission_start_us = duneos_hal_monotonic_us();
    (void)duneos_tusb_timer_start("usb_commission", 1000, true, commission_cb);
#ifdef DUNEOS_USB_OTG_PHY
    (void)duneos_tusb_timer_start("usb_fast", 2, true, fast_sample_cb);
#endif
#endif
#endif

#ifdef DUNEOS_USB_OTG_PHY
    duneos_hal_usb_phy_take();
#endif
}

void drv_usb_mode_b_console(void);

/* The PHY goes back to USB-Serial/JTAG at once: /dev/ttyGS0 answers ENODEV from now on (usb_shell
 * idles), esptool reaches the chip, and on the P4 jtag_shell is the shell the board comes up with. */
static void start_failed(void)
{
    s_start_failed = true;
    duneos_hal_usb_phy_release();
    guard_clear();
    drv_usb_cdc_disable();
    drv_usb_mode_b_console();
}

static void after_the_start(void)
{
#ifdef DUNEOS_USB_OTG_PHY
    klog_i(TAG, "USB-Serial-JTAG pad enabled=%d", duneos_hal_usb_jtag_pad_enabled() ? 1 : 0);
#endif
#ifdef CONFIG_DUNEOS_USB_COMMISSION_DETACHED
    tud_disconnect();
    klog_w(TAG, "commissioning: the device is kept detached on purpose");
#endif
}

#endif /* CONFIG_DUNEOS_DRV_USB_CDC */

/* -------------------------------------------------------------------------
 * Phase 1: called BEFORE any klog from vfs.c
 * ---------------------------------------------------------------------- */

void drv_usb_preinit(void)
{
    uint8_t mac[6];
    if (duneos_hal_usb_chip_mac(mac)) mtp_usb_serial_from_mac(mac, s_serial);

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    drv_usb_cdc_preinit();
    before_the_phy();
#endif
    int rc = device_start();
    if (rc != 0) {
        klog_e(TAG, "the USB device did not start: %d", rc);
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
        start_failed();
#endif
        return;
    }
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    after_the_start();
    klog_i(TAG, "USB CDC: /dev/ttyGS0 ready");
    /* Boot messages reach /dev/ttyACM0 on the PC; those before the enumeration are lost. */
    drv_usb_cdc_attach_log();
#endif
    klog_i(TAG, "TinyUSB device stack started");
}

/* -------------------------------------------------------------------------
 * Phase 2: MSC storage — called from vfs_dev.c after SD is mounted
 * ---------------------------------------------------------------------- */

void drv_usb_register(void)
{
#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    if (!s_device_up) return;

    if (!duneos_vfs_get_sd_card()) {
        klog_w(TAG, "USB MSC enabled but SD card not mounted — MSC unavailable");
        return;
    }

    /* The host reads and writes raw sectors; /sd stays mounted here (vfs.c). Until now
     * drv_usb_msc_io.c answered "no medium". */
    s_storage_ready = true;
    duneos_vfs_sd_set_host_probe(host_has_the_medium);
    klog_i(TAG, "USB MSC: SD card registered (raw sector mode)");
#endif
}

/* -------------------------------------------------------------------------
 * SPEC-usb-01 — software download-mode entry + one-shot USB-mode switch.
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_USB_CDC

void duneos_reboot_download(void)
{
#ifdef DUNEOS_USB_OTG_PHY
    /* Mode B, where esptool resets the chip into the ROM by itself, as it does at every flash of
     * this board: nothing persistent can trap it in the ROM. */
    restart_in_mode_b(DUNEOS_USB_REASON_USER);
#else
    sd_quiesce_before_reset();
    guard_clear();
    duneos_hal_usb_enter_download();
#endif
}

void drv_usb_touch_perform(duneos_usb_touch_action_t action)
{
    if (action == DUNEOS_USB_TOUCH_DOWNLOAD)
        duneos_reboot_download();
    else if (action == DUNEOS_USB_TOUCH_REBOOT)
        drv_usb_restart();
}

void duneos_usb_set_boot_mode(int mode)
{
    if (mode == DUNEOS_USB_BOOT_MODE_B)
        restart_in_mode_b(DUNEOS_USB_REASON_USER);
    else if (mode == DUNEOS_USB_BOOT_MODE_A) {
        duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_MODE, 0);
        drv_usb_restart();
    }
}

static const char *mode_b_reason_text(int reason)
{
    if (s_start_failed)
        return "the USB device did not start";
    switch (reason) {
    case DUNEOS_USB_REASON_CRASH_GUARD:
        return "two boots in a row ended within 10 s of the PHY being taken";
    case DUNEOS_USB_REASON_UNCONFIGURED:
        return "commissioning build: no host configured the bus in time";
    default:
        return "requested (usbmode jtag, reboot --download)";
    }
}

bool drv_usb_boot_wants_tinyusb(void)
{
    duneos_hal_usb_phy_release();
    if (esp_register_shutdown_handler(usb_shutdown_cb) != ESP_OK)
        klog_w(TAG, "shutdown handler not registered: a restart counts as a fault, and does not give the PHY back");

    uint32_t reg = duneos_hal_usb_retained_read(DUNEOS_HAL_USB_RET_MODE);
    uint32_t cleared;
    int mode = duneos_usb_boot_consume(reg, &cleared);
    duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_MODE, cleared);
    if (mode == DUNEOS_USB_BOOT_MODE_B)
        s_mode_b_reason = duneos_usb_boot_reason(reg);

    uint32_t guard_next;
    int guard_mode = duneos_usb_guard_boot(duneos_hal_usb_retained_read(DUNEOS_HAL_USB_RET_GUARD),
                                           &guard_next);
    duneos_hal_usb_retained_write(DUNEOS_HAL_USB_RET_GUARD, guard_next);
    if (mode == DUNEOS_USB_BOOT_MODE_A && guard_mode == DUNEOS_USB_BOOT_MODE_B) {
        mode = DUNEOS_USB_BOOT_MODE_B;
        s_mode_b_reason = DUNEOS_USB_REASON_CRASH_GUARD;
    }

#if defined(CONFIG_DUNEOS_USB_COMMISSION) && defined(DUNEOS_USB_OTG_PHY)
    bool fallback_armed = s_commission_armed == COMMISSION_ARMED_MAGIC;
    s_commission_armed = 0;
    if (mode == DUNEOS_USB_BOOT_MODE_A && fallback_armed && esp_reset_reason() == ESP_RST_WDT) {
        mode = DUNEOS_USB_BOOT_MODE_B;
        s_mode_b_reason = DUNEOS_USB_REASON_UNCONFIGURED;
    }
#endif
    return mode == DUNEOS_USB_BOOT_MODE_A;
}

/* On the P4 mode B has a shell: USB-Serial-JTAG on PHY 0, its driver behind /dev/secondary
 * (the secondary console ESP-IDF registers; jtag_shell opens it). */
void drv_usb_mode_b_console(void)
{
#ifdef DUNEOS_USB_OTG_PHY
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "usb_serial_jtag_driver_install: %s", esp_err_to_name(err));
        return;
    }
    usb_serial_jtag_vfs_use_driver();
    usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_CR);
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
#endif
    klog_w(TAG, "USB mode B (USB-Serial-JTAG): %s", mode_b_reason_text(s_mode_b_reason));
#if defined(CONFIG_DUNEOS_USB_COMMISSION) && defined(DUNEOS_USB_OTG_PHY)
    if (duneos_hal_usb_diag_valid()) {
        char line[420];
        klog_w(TAG, "usb diag of the previous run (fields shown when they change):");
        for (uint32_t n = 0; duneos_hal_usb_diag_line(n, line, sizeof(line)); n++) {
            /* klog keeps about 100 characters of a line: cut at a space, never in a value. */
            const char *p = line;
            while (strlen(p) > 96) {
                size_t cut = 96;
                while (cut > 1 && p[cut] != ' ')
                    cut--;
                klog_w(TAG, "diag %.*s", (int)cut, p);
                p += cut;
                while (*p == ' ')
                    p++;
            }
            klog_w(TAG, "diag %s", p);
        }
        duneos_hal_usb_diag_reset();
    }
#endif
}

#endif /* CONFIG_DUNEOS_DRV_USB_CDC */
