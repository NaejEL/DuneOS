/*
 * drv_usb.c — TinyUSB device driver for DuneOS
 *
 * Two-phase init:
 *
 *   drv_usb_preinit()   — called as the FIRST thing in duneos_vfs_init(), before
 *                         any klog/printf.  Installs the TinyUSB hardware stack and
 *                         the CDC-ACM class so that _write() (printf) works.
 *                         With CONFIG_ESP_CONSOLE_USB_CDC=y, _write() routes
 *                         through TinyUSB CDC; that means TinyUSB must be up
 *                         before the very first console write.
 *
 *   drv_usb_register()  — called from vfs_dev.c AFTER duneos_vfs_mount_sd().
 *                         Registers the SD card as the MSC storage backend.
 *                         The MSC interface is already present in the USB descriptor
 *                         from preinit; the host sees "no media" until this runs.
 *
 * MTP (the default file transfer, SD-BUSY-01) is a class driver of its own
 * (drv_usb_mtp.c): no storage backend to register, the board keeps /sd.
 * usb.msc replaces it with the raw-sector exposure below and is exclusive.
 *
 * MSC lifecycle:
 *   The storage stays in MOUNT_USB mode for good: vfs.c owns the one FAT mount of
 *   /sd, and switching to MOUNT_APP would register a second one on the same
 *   path. From the host's first sector transfer until the bus is
 *   unconfigured, device-side SD commands are refused instead
 *   (duneos_vfs_sd_set_host_probe).
 */

#include "duneos/klog.h"
#include "duneos/mtp_identity.h"
#include "duneos/vfs.h"
#include "board_config.h"
#include "drv_usb_msc_priv.h"

#include "tinyusb.h"
#include "tinyusb_default_config.h"

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
#include "tinyusb_msc.h"
#include "sdmmc_cmd.h"
#endif

#ifdef CONFIG_DUNEOS_DRV_USB_MTP
#include "drv_usb_mtp_priv.h"
#endif

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
#include "drv_usb_cdc_priv.h"
#include "tinyusb_cdc_acm.h"
#include "duneos/usb_boot_mode.h"
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"
#include "esp_rom_sys.h"
#endif

#include "esp_mac.h"
#include <string.h>
#include <stdbool.h>

static const char *TAG = "duneos/usb";

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
/* True once tinyusb_driver_install() succeeds in drv_usb_preinit(). When mode B
 * (SPEC-usb-01) skips preinit, this stays false and drv_usb_register() must not
 * touch the (uninstalled) MSC storage backend. Only MSC gating reads it. */
static bool s_usb_stack_up = false;
#endif

/* -------------------------------------------------------------------------
 * USB device descriptors
 * ---------------------------------------------------------------------- */

/* VID 0x303A = Espressif Systems (dev use); PID 0x4DAE = DuneOS device */
static const tusb_desc_device_t s_device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x4DAE,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

static char s_serial[MTP_USB_SERIAL_SIZE] = MTP_USB_SERIAL;

#ifdef CONFIG_DUNEOS_DRV_USB_MTP
const char *drv_usb_serial(void)
{
    return s_serial;
}
#endif

static const char *s_string_desc[] = {
    "\x09\x04",          /* 0: language = English (0x0409) */
    MTP_USB_MANUFACTURER,  /* 1 */
    MTP_USB_PRODUCT,       /* 2 */
    s_serial,              /* 3: the chip MAC, set in drv_usb_preinit() */
    "DuneOS CDC",        /* 4: CDC Interface */
#ifdef CONFIG_DUNEOS_DRV_USB_MTP
    "DuneOS MTP",        /* 5: MTP Interface */
#else
    "DuneOS MSC",        /* 5: MSC Interface */
#endif
};

/* -------------------------------------------------------------------------
 * Configuration descriptor — built at compile time based on enabled classes
 * ---------------------------------------------------------------------- */

#if defined(CONFIG_DUNEOS_DRV_USB_MTP) && defined(CONFIG_DUNEOS_DRV_USB_CDC)

/* Composite: CDC (2 interfaces) + MTP (1 interface, bulk pair + event) */
enum { ITF_CDC_CMD = 0, ITF_CDC_DATA, ITF_MTP, ITF_TOTAL };
enum {
    EP_CTRL_OUT = 0x00, EP_CTRL_IN  = 0x80,
    EP_CDC_NOTIF = 0x81,
    EP_CDC_OUT   = 0x02, EP_CDC_IN   = 0x82,
    EP_MTP_OUT   = 0x03, EP_MTP_IN   = 0x83, EP_MTP_EVT = 0x84,
};
#define CFG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + DRV_USB_MTP_DESC_LEN)

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC_CMD, 4, EP_CDC_NOTIF, 8,
                       EP_CDC_OUT, EP_CDC_IN, 64),
    DRV_USB_MTP_DESCRIPTOR(ITF_MTP, 5, EP_MTP_OUT, EP_MTP_IN, EP_MTP_EVT),
};

#elif defined(CONFIG_DUNEOS_DRV_USB_MTP)

/* MTP only */
enum { ITF_MTP = 0, ITF_TOTAL };
enum {
    EP_CTRL_OUT = 0x00, EP_CTRL_IN = 0x80,
    EP_MTP_OUT  = 0x01, EP_MTP_IN  = 0x81, EP_MTP_EVT = 0x82,
};
#define CFG_DESC_LEN (TUD_CONFIG_DESC_LEN + DRV_USB_MTP_DESC_LEN)

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    DRV_USB_MTP_DESCRIPTOR(ITF_MTP, 5, EP_MTP_OUT, EP_MTP_IN, EP_MTP_EVT),
};

#elif defined(CONFIG_DUNEOS_DRV_USB_MSC) && defined(CONFIG_DUNEOS_DRV_USB_CDC)

/* Composite: CDC (2 interfaces) + MSC (1 interface) */
enum { ITF_CDC_CMD = 0, ITF_CDC_DATA, ITF_MSC, ITF_TOTAL };
enum {
    EP_CTRL_OUT = 0x00, EP_CTRL_IN  = 0x80,
    EP_CDC_NOTIF = 0x81,
    EP_CDC_OUT   = 0x02, EP_CDC_IN   = 0x82,
    EP_MSC_OUT   = 0x03, EP_MSC_IN   = 0x83,
};
#define CFG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN)

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC_CMD, 4, EP_CDC_NOTIF, 8,
                       EP_CDC_OUT, EP_CDC_IN, 64),
    TUD_MSC_DESCRIPTOR(ITF_MSC, 5, EP_MSC_OUT, EP_MSC_IN, 64),
};

#elif defined(CONFIG_DUNEOS_DRV_USB_MSC)

/* MSC only */
enum { ITF_MSC = 0, ITF_TOTAL };
enum {
    EP_CTRL_OUT = 0x00, EP_CTRL_IN = 0x80,
    EP_MSC_OUT  = 0x01, EP_MSC_IN  = 0x81,
};
#define CFG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_MSC_DESCRIPTOR(ITF_MSC, 5, EP_MSC_OUT, EP_MSC_IN, 64),
};

#elif defined(CONFIG_DUNEOS_DRV_USB_CDC)

/* CDC only */
enum { ITF_CDC_CMD = 0, ITF_CDC_DATA, ITF_TOTAL };
enum {
    EP_CTRL_OUT  = 0x00, EP_CTRL_IN   = 0x80,
    EP_CDC_NOTIF = 0x81,
    EP_CDC_OUT   = 0x02, EP_CDC_IN    = 0x82,
};
#define CFG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC_CMD, 4, EP_CDC_NOTIF, 8,
                       EP_CDC_OUT, EP_CDC_IN, 64),
};

#endif /* class combinations */

/* -------------------------------------------------------------------------
 * MSC storage handle
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
static tinyusb_msc_storage_handle_t s_msc_hdl = NULL;

static void msc_mount_changed_cb(tinyusb_msc_storage_handle_t hdl,
                                  tinyusb_msc_event_t *event,
                                  void *arg)
{
    (void)hdl; (void)arg;
    if (event->mount_point == TINYUSB_MSC_STORAGE_MOUNT_APP)
        klog_i(TAG, "MSC: SD remounted to /sd (host ejected)");
    else
        klog_i(TAG, "MSC: SD exposed to USB host — /sd unmounted");
}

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
static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_DETACHED)
        duneos_msc_host_event(&s_host, DUNEOS_MSC_EV_DETACH);
}

#endif /* CONFIG_DUNEOS_DRV_USB_MSC */

/* -------------------------------------------------------------------------
 * Phase 1: hardware + class init — called BEFORE any klog from vfs.c
 * ---------------------------------------------------------------------- */

void drv_usb_preinit(void)
{
    esp_err_t err;

    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) == ESP_OK) mtp_usb_serial_from_mac(mac, s_serial);

#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    /* Install MSC driver before tinyusb_driver_install.  No storage instance
     * yet — SCSI returns "no media" until drv_usb_register() supplies the
     * SD card handle after the SD is mounted. */
    tinyusb_msc_driver_config_t drv_cfg = {
        .user_flags.auto_mount_off = 1,
        .callback     = msc_mount_changed_cb,
        .callback_arg = NULL,
    };
    err = tinyusb_msc_install_driver(&drv_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        /* klog may or may not reach the host here; logged anyway for UART mode */
        klog_e(TAG, "MSC driver install failed: %s", esp_err_to_name(err));
    }
#endif

#if defined(CONFIG_DUNEOS_DRV_USB_CDC) && !defined(CONFIG_ESP_CONSOLE_USB_CDC)
    /* Ring buffer + semaphore for /dev/ttyUSB0 — only when DuneOS owns CDC I/O.
     * Skipped when the ESP console subsystem owns CDC (console mode). */
    drv_usb_cdc_preinit();
#endif

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device             = &s_device_desc;
    tusb_cfg.descriptor.full_speed_config  = s_config_desc;
    tusb_cfg.descriptor.string             = s_string_desc;
    tusb_cfg.descriptor.string_count       =
        sizeof(s_string_desc) / sizeof(s_string_desc[0]);
#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    tusb_cfg.event_cb = usb_event_cb;
#endif
#ifdef CONFIG_DUNEOS_DRV_USB_MTP
    /* The MTP responder runs VFS/FatFS calls on this task; esp_tinyusb's 4096
     * default leaves them under 1 KiB of headroom (docs/dev/usb-mtp.md). */
    tusb_cfg.task.size = DRV_USB_MTP_TASK_STACK;
#endif

    err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) {
        klog_e(TAG, "tinyusb_driver_install failed: %s", esp_err_to_name(err));
        return;
    }
#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    s_usb_stack_up = true;
#endif

    /* From this point klog/printf are safe in CDC console mode. */

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    tinyusb_config_cdcacm_t cdc_cfg = {
        .cdc_port                    = TINYUSB_CDC_ACM_0,
#ifdef CONFIG_ESP_CONSOLE_USB_CDC
        /* ESP-IDF console owns CDC I/O — null callbacks; the console subsystem
         * registers its own RX handler after tinyusb_cdcacm_init(). */
        .callback_rx                 = NULL,
        .callback_rx_wanted_char     = NULL,
        .callback_line_state_changed = NULL,
        .callback_line_coding_changed = NULL,
#else
        .callback_rx                 = drv_usb_cdc_rx_cb,
        .callback_rx_wanted_char     = NULL,
        .callback_line_state_changed = drv_usb_cdc_line_state_cb,
        .callback_line_coding_changed = drv_usb_cdc_line_coding_cb,
#endif
    };
    err = tinyusb_cdcacm_init(&cdc_cfg);
    if (err != ESP_OK)
        klog_e(TAG, "CDC ACM init failed: %s", esp_err_to_name(err));
    else {
        klog_i(TAG, "USB CDC: %s",
#ifdef CONFIG_ESP_CONSOLE_USB_CDC
               "console mode (printf -> /dev/ttyACM0; UART0 free for apps)"
#else
               "/dev/ttyUSB0 ready"
#endif
               );
#ifndef CONFIG_ESP_CONSOLE_USB_CDC
        /* Route klog/ESP_LOG to CDC so boot messages appear in /dev/ttyACM0.
         * Early pre-enumeration messages are lost (TX FIFO cleared on reset).
         * Messages from app tasks will interleave with usb_shell output —
         * acceptable for debugging; remove this call to suppress. */
        drv_usb_cdc_attach_log();
#endif
    }
#endif /* CONFIG_DUNEOS_DRV_USB_CDC */

    klog_i(TAG, "TinyUSB device stack started");
}

/* -------------------------------------------------------------------------
 * Phase 2: MSC storage backend — called from vfs_dev.c after SD is mounted
 * ---------------------------------------------------------------------- */

void drv_usb_register(void)
{
#ifdef CONFIG_DUNEOS_DRV_USB_MSC
    if (!s_usb_stack_up) {
        /* Mode B (SPEC-usb-01): TinyUSB was never installed — no MSC. */
        return;
    }

    sdmmc_card_t *card = duneos_vfs_get_sd_card();
    if (!card) {
        klog_w(TAG, "USB MSC enabled but SD card not mounted — MSC unavailable");
        return;
    }

    /* MOUNT_USB: serve raw sectors to the host; vfs.c already owns /sd via
     * esp_vfs_fat_sdspi_mount and we must not attempt to re-register it. */
    tinyusb_msc_storage_config_t msc_cfg = {
        .mount_point       = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .medium.card       = card,
        .fat_fs.base_path  = "/sd",
    };
    esp_err_t err = tinyusb_msc_new_storage_sdmmc(&msc_cfg, &s_msc_hdl);
    if (err != ESP_OK)
        klog_e(TAG, "MSC storage init failed: %s", esp_err_to_name(err));
    else {
        s_storage_ready = true;
        duneos_vfs_sd_set_host_probe(host_has_the_medium);
        klog_i(TAG, "USB MSC: SD card storage registered (raw sector mode)");
    }
#endif
}

/* -------------------------------------------------------------------------
 * SPEC-usb-01 — software download-mode entry + one-shot USB-mode switch.
 * Only native-USB (TinyUSB OTG) boards compile this; on USB-Serial-JTAG boards
 * esptool's auto-reset already works and the feature is absent.
 * ---------------------------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_USB_CDC

/* The pure helper's bit value must equal the SoC register definition. */
_Static_assert(DUNEOS_RTC_FORCE_DOWNLOAD_BOOT == RTC_CNTL_FORCE_DOWNLOAD_BOOT,
               "FORCE_DOWNLOAD_BOOT bit mismatch vs soc/rtc_cntl_reg.h");

void duneos_reboot_download(void)
{
    duneos_download_perform((volatile uint32_t *)RTC_CNTL_OPTION1_REG,
                            esp_rom_software_reset_system);
}

void drv_usb_touch_perform(duneos_usb_touch_action_t action)
{
    if (action == DUNEOS_USB_TOUCH_DOWNLOAD)
        duneos_reboot_download();
    else if (action == DUNEOS_USB_TOUCH_REBOOT)
        esp_rom_software_reset_system();
}

void duneos_usb_set_boot_mode(int mode)
{
    if (mode != DUNEOS_USB_BOOT_MODE_A && mode != DUNEOS_USB_BOOT_MODE_B)
        return;
    REG_WRITE(RTC_CNTL_STORE6_REG, duneos_usb_boot_encode(mode));
    esp_rom_software_reset_system();
}

bool drv_usb_boot_wants_tinyusb(void)
{
    uint32_t reg = REG_READ(RTC_CNTL_STORE6_REG);
    uint32_t cleared;
    int mode = duneos_usb_boot_consume(reg, &cleared);
    REG_WRITE(RTC_CNTL_STORE6_REG, cleared);
    return mode == DUNEOS_USB_BOOT_MODE_A;
}

#endif /* CONFIG_DUNEOS_DRV_USB_CDC */
