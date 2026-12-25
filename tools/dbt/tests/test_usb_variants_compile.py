"""PORT-P4-11 AC14: every variant of the shared-connector USB driver compiles without a warning.

The commissioning builds (`--net-tune usb-fallback*`) are never shipped, so no kernel build of the
gates compiles their `#ifdef` branches: a marker used above its declaration, then a callback left
unused, both reached a build bench unseen. The host gcc checks `drv_usb.c`, from the git index,
against stubs of the SDK names it uses; the stubs say nothing about the SDK's own signatures.
"""

import re
import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
USB_DIR = "kernel/duneos_kernel/src/drivers/usb/"
DRV_USB = USB_DIR + "drv_usb.c"
VARIANTS = ("usb-fallback", "usb-fallback-detached", "usb-fallback-watchdog",
            "usb-fallback-slave", "usb-fallback-ep0fix", "usb-fallback-cachefix")

SDK = """
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
enum { ESP_OK = 0, ESP_ERR_INVALID_STATE = 0x103 };
const char *esp_err_to_name(esp_err_t e);
#define RTC_NOINIT_ATTR
typedef enum { ESP_RST_WDT = 1 } esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
esp_err_t esp_register_shutdown_handler(void (*fn)(void));
void esp_rom_delay_us(uint32_t us);
esp_err_t esp_efuse_mac_get_default(uint8_t *mac);

typedef struct sdmmc_card sdmmc_card_t;

typedef struct esp_timer *esp_timer_handle_t;
typedef enum { ESP_TIMER_TASK } esp_timer_dispatch_t;
typedef struct {
    void (*callback)(void *);
    void *arg;
    esp_timer_dispatch_t dispatch_method;
    const char *name;
    bool skip_unhandled_events;
} esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h);
esp_err_t esp_timer_start_once(esp_timer_handle_t h, uint64_t us);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t h, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t h);
int64_t esp_timer_get_time(void);

typedef struct { int tx, rx; } usb_serial_jtag_driver_config_t;
#define USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT() { 256, 256 }
enum { ESP_LINE_ENDINGS_CR, ESP_LINE_ENDINGS_CRLF };
esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *c);
void usb_serial_jtag_vfs_use_driver(void);
void usb_serial_jtag_vfs_set_rx_line_endings(int e);
void usb_serial_jtag_vfs_set_tx_line_endings(int e);

typedef struct {
    uint8_t bLength, bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    uint16_t idVendor, idProduct, bcdDevice;
    uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} tusb_desc_device_t;
enum {
    TUSB_DESC_DEVICE = 1, TUSB_DESC_INTERFACE = 4, TUSB_DESC_ENDPOINT = 5, TUSB_CLASS_MISC = 0xEF,
    MISC_SUBCLASS_COMMON = 2, MISC_PROTOCOL_IAD = 1, CFG_TUD_ENDPOINT0_SIZE = 64,
    TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP = 32, TUSB_XFER_BULK = 2, TUSB_XFER_INTERRUPT = 3,
    TUD_CONFIG_DESC_LEN = 9, TUD_CDC_DESC_LEN = 66,
};
#define U16_TO_U8S_LE(v) (uint8_t)(v), (uint8_t)((v) >> 8)
#define TUD_CONFIG_DESCRIPTOR(n, itf, s, len, att, ma) n, itf, s, U16_TO_U8S_LE(len), att, ma
#define TUD_CDC_DESCRIPTOR(itf, s, notif, nsz, out, in, sz) itf, s, notif, nsz, out, in, sz
bool tud_disconnect(void);
bool tud_mounted(void);

typedef struct { int type; } cdcacm_event_t;
typedef void (*tusb_cdcacm_callback_t)(int itf, cdcacm_event_t *event);
enum { TINYUSB_CDC_ACM_0, TINYUSB_PORT_FULL_SPEED_0, TINYUSB_PORT_HIGH_SPEED_0 };
typedef struct {
    int cdc_port;
    tusb_cdcacm_callback_t callback_rx, callback_rx_wanted_char, callback_line_state_changed,
        callback_line_coding_changed;
} tinyusb_config_cdcacm_t;
esp_err_t tinyusb_cdcacm_init(const tinyusb_config_cdcacm_t *c);
typedef struct {
    int port;
    struct {
        const tusb_desc_device_t *device;
        const uint8_t *full_speed_config;
        const char **string;
        int string_count;
    } descriptor;
    struct { int size; } task;
} tinyusb_config_t;
#define TINYUSB_DEFAULT_CONFIG() { .port = TINYUSB_PORT_HIGH_SPEED_0 }
esp_err_t tinyusb_driver_install(const tinyusb_config_t *c);
"""

SDK_HEADERS = ("tinyusb.h", "tinyusb_default_config.h", "tinyusb_cdc_acm.h", "tusb.h",
               "driver/usb_serial_jtag.h", "driver/usb_serial_jtag_vfs.h", "esp_attr.h",
               "esp_system.h", "esp_timer.h", "esp_mac.h", "esp_rom_sys.h", "esp_err.h",
               "sdmmc_cmd.h")


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _options(variant) -> list[str]:
    if variant is None:
        return []
    text = _index(f"tests/board/net_tune/{variant}.defaults")
    found = re.findall(r"^(CONFIG_\w+)=y$", text, flags=re.M)
    assert "CONFIG_DUNEOS_USB_COMMISSION" in found
    return found


def _compile(tmp_path, variant, mutate=None):
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed: the host C suite is built with it"
    src, sdk = tmp_path / "usb", tmp_path / "sdk"
    src.mkdir()
    for name in ("drv_usb.c", "drv_usb_msc_priv.h", "drv_usb_mtp_priv.h", "drv_usb_cdc_priv.h"):
        text = _index(USB_DIR + name)
        if mutate and name == "drv_usb.c":
            assert mutate[0] in text
            text = text.replace(mutate[0], mutate[1], 1)
        (src / name).write_text(text)
    for name in SDK_HEADERS:
        (sdk / name).parent.mkdir(parents=True, exist_ok=True)
        (sdk / name).write_text('#include "sdk_stub.h"\n')
    (sdk / "sdk_stub.h").write_text(SDK)
    (sdk / "board_config.h").write_text("#define DUNEOS_USB_OTG_PHY 0\n")
    options = ["CONFIG_DUNEOS_DRV_USB_CDC", "CONFIG_DUNEOS_DRV_USB_MTP", *_options(variant)]
    return subprocess.run(
        # -c, not -fsyntax-only: gcc looks for unused functions only when it generates code.
        [gcc, "-std=gnu17", "-c", "-o", str(tmp_path / "drv_usb.o"), "-Wall", "-Werror",
         *(f"-D{o}=1" for o in options),
         f"-I{src}", f"-I{sdk}", f"-I{REPO_ROOT / 'kernel/duneos_kernel/include'}",
         str(src / "drv_usb.c")],
        capture_output=True, text=True)


@pytest.mark.parametrize("variant", [None, *VARIANTS])
def test_the_driver_compiles_without_a_warning(tmp_path, variant):
    done = _compile(tmp_path, variant)
    assert done.returncode == 0, done.stderr


def test_a_marker_without_its_declaration_is_caught(tmp_path):
    done = _compile(tmp_path, "usb-fallback",
                    ("static RTC_NOINIT_ATTR uint32_t s_commission_armed;", ""))
    assert done.returncode != 0 and "s_commission_armed" in done.stderr


def test_a_timer_callback_left_unused_is_caught(tmp_path):
    guard = " && !defined(CONFIG_DUNEOS_USB_COMMISSION_NO_TIMER)"
    done = _compile(tmp_path, "usb-fallback-watchdog", (guard, ""))
    assert done.returncode != 0 and "commission_cb" in done.stderr
