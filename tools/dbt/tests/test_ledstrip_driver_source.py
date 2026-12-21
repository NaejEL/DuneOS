"""LED-01 AC7 — the properties of the kernel node that no host binary can run:
registration, finite waits, one opener, the pure unit doing the arithmetic."""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DRV = (REPO_ROOT / "kernel/duneos_kernel/src/drivers/led/drv_ledstrip.c").read_text()
HAL = (REPO_ROOT / "arch/xtensa_esp32s3/hal/hal_ledstrip.c").read_text()
HAL_H = (REPO_ROOT / "kernel/duneos_kernel/include/duneos/hal_ledstrip.h").read_text()


def _code(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_the_driver_registers_at_priority_five_and_claims_nothing_at_registration():
    assert "DUNEOS_DRIVER_REGISTER(5, drv_ledstrip_register)" in DRV
    body = _code(DRV).split("void drv_ledstrip_register(void)", 1)[1]
    assert "duneos_hal_ledstrip_claim" not in body.split("#else", 1)[0]


def test_no_wait_is_unbounded():
    for text in (DRV, HAL):
        assert "portMAX_DELAY" not in text
        assert "OSAL_WAIT_FOREVER" not in text
    waits = re.findall(r"rmt_tx_wait_all_done\([^;]*;", HAL)
    assert len(waits) == 1 and "timeout_ms" in waits[0] and "-1" not in waits[0]


def test_a_stalled_frame_cannot_block_the_next_transmit():
    code = _code(HAL)
    assert re.search(r"\.flags\.queue_nonblocking\s*=\s*1", code)
    send = code.split("duneos_hal_ledstrip_send", 1)[1].split("duneos_hal_ledstrip_release", 1)[0]
    timeout_branch = send.split("ESP_ERR_TIMEOUT", 1)[1]
    assert "rmt_disable" in timeout_branch and "rmt_enable" in timeout_branch


def test_a_stalled_transmitter_reports_etimedout():
    assert "-ETIMEDOUT" in HAL


def test_the_node_is_single_opener_and_names_ebusy():
    body = _code(DRV).split("static int strip_open", 1)[1].split("static int strip_close", 1)[0]
    assert "s->opened" in body and "-EBUSY" in body


def test_open_claims_and_close_blanks_then_releases():
    code = _code(DRV)
    opened = code.split("static int strip_open", 1)[1].split("static int strip_close", 1)[0]
    assert "duneos_hal_ledstrip_claim" in opened and "klog_w" in opened
    closed = code.split("static int strip_close", 1)[1].split("static ssize_t strip_write", 1)[0]
    assert closed.index("memset(s->pix, 0") < closed.index("emit(s)") \
        < closed.index("duneos_hal_ledstrip_release")


def test_the_driver_calls_the_pure_unit_instead_of_redoing_it():
    for fn in ("ledstrip_scale8", "ledstrip_cap_frame", "ledstrip_permute",
               "ledstrip_write_pixels", "ledstrip_frame_us"):
        assert fn + "(" in DRV, fn
    assert "FastLED" not in DRV and "LEDSTRIP_MA_RED" not in _code(DRV)


def test_the_hal_builds_its_encoder_from_the_pure_unit_and_has_no_timing_literal():
    code = _code(HAL)
    assert "ledstrip_timing(" in code and "LEDSTRIP_RMT_RES_HZ" in code
    assert not re.search(r"\b(400|850|800|450|300|900|600)\b", code)
    assert "7u - (i & 7u)" in code      # most significant bit first
    assert "duneos_hal_ledstrip_send" in HAL_H


def test_the_hal_header_names_no_sdk_type():
    assert "esp_" not in HAL_H and "rmt_" not in HAL_H and "freertos" not in HAL_H


def test_the_kernel_symbol_table_and_abi_are_untouched():
    abi = (REPO_ROOT / "kernel/duneos_kernel/include/duneos/abi.h").read_text()
    symbols = (REPO_ROOT / "kernel/duneos_kernel/src/symbols.c").read_text()
    assert "ledstrip" not in abi.lower() and "ledstrip" not in symbols.lower()
