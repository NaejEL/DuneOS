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
VARIANTS = ("usb-fallback", "usb-fallback-detached", "usb-fallback-watchdog")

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

typedef struct { int tx, rx; } usb_serial_jtag_driver_config_t;
#define USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT() { 256, 256 }
enum { ESP_LINE_ENDINGS_CR, ESP_LINE_ENDINGS_CRLF };
esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *c);
void usb_serial_jtag_vfs_use_driver(void);
void usb_serial_jtag_vfs_set_rx_line_endings(int e);
void usb_serial_jtag_vfs_set_tx_line_endings(int e);

typedef struct { uint8_t bytes[18]; } tusb_desc_device_t;
enum { CFG_TUD_ENDPOINT0_SIZE = 64 };
typedef enum { TUSB_ROLE_DEVICE = 1 } tusb_role_t;
typedef enum { TUSB_SPEED_FULL = 0 } tusb_speed_t;
typedef struct { tusb_role_t role; tusb_speed_t speed; } tusb_rhport_init_t;
bool tusb_init(uint8_t rhport, const tusb_rhport_init_t *init);
void tud_task(void);
bool tud_disconnect(void);
bool tud_mounted(void);
"""

SDK_HEADERS = ("tusb.h", "driver/usb_serial_jtag.h", "driver/usb_serial_jtag_vfs.h", "esp_attr.h",
               "esp_system.h", "esp_rom_sys.h")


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


def _compile(tmp_path, variant, mutate=None, board="#define DUNEOS_USB_OTG_PHY 0\n"):
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed: the host C suite is built with it"
    src, sdk = tmp_path / "usb", tmp_path / "sdk"
    src.mkdir()
    for name in ("drv_usb.c", "drv_usb_msc_priv.h", "drv_usb_mtp_priv.h", "drv_usb_cdc_priv.h", "usb_desc.h",
                 "tusb/tusb_osal.h"):
        text = _index(USB_DIR + name)
        if mutate and name == "drv_usb.c":
            assert mutate[0] in text
            text = text.replace(mutate[0], mutate[1], 1)
        (src / Path(name).name).write_text(text)
    for name in SDK_HEADERS:
        (sdk / name).parent.mkdir(parents=True, exist_ok=True)
        (sdk / name).write_text('#include "sdk_stub.h"\n')
    (sdk / "sdk_stub.h").write_text(SDK)
    (sdk / "board_config.h").write_text(board)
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


@pytest.mark.parametrize("variant", [None, "usb-fallback", "usb-fallback-detached"])
def test_the_esp32s3_compiles_without_a_warning(tmp_path, variant):
    done = _compile(tmp_path, variant, board="")
    assert done.returncode == 0, done.stderr


def test_a_marker_without_its_declaration_is_caught(tmp_path):
    done = _compile(tmp_path, "usb-fallback",
                    ("static RTC_NOINIT_ATTR uint32_t s_commission_armed;", ""))
    assert done.returncode != 0 and "s_commission_armed" in done.stderr


def test_a_timer_callback_left_unused_is_caught(tmp_path):
    guard = " && !defined(CONFIG_DUNEOS_USB_COMMISSION_NO_TIMER)"
    done = _compile(tmp_path, "usb-fallback-watchdog", (guard, ""))
    assert done.returncode != 0 and "commission_cb" in done.stderr
