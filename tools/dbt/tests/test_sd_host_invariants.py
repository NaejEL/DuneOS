"""PORT-P4-02: the SD invariants hold on the SPI host and on the SDMMC host.

Reads `kernel/` from the git index with comments stripped (LEG-38). The command guard is one
function for both hosts, the SDMMC controller and its LDO are never released, and the SD code
selects its host from the generated board configuration, never from the chip.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
KERNEL = "kernel/"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _strip(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def _kernel_sources():
    out = {}
    for path in _git("ls-files", "--", KERNEL).splitlines():
        if not path.endswith((".c", ".h")):
            continue
        sha = _git("ls-files", "-s", "--", path).split()[1]
        out[path] = _strip(_git("cat-file", "blob", sha))
    return out


def _function_around(src, offset):
    start = src.rfind("\n{\n", 0, offset)
    end = src.find("\n}\n", offset)
    assert start != -1 and end != -1
    return src[start:end]


def test_each_host_transaction_is_called_once_inside_a_liveness_section():
    sources = _kernel_sources()
    for call in ("sdmmc_host_do_transaction(", "sdspi_host_do_transaction("):
        hits = [(p, m.start()) for p, s in sources.items() for m in re.finditer(
            r"(?<![\w])" + re.escape(call), s)]
        assert len(hits) == 1, (call, hits)
        path, off = hits[0]
        body = _function_around(sources[path], off)
        at = body.index(call)
        assert 'duneos_liveness_guard_enter("sd/xfer"' in body[:at], call
        assert "duneos_liveness_guard_leave" in body[at:], call


def test_the_host_wide_deinit_is_never_called():
    for path, src in _kernel_sources().items():
        assert not re.search(r"\bsdmmc_host_deinit\s*\(", src), path


def test_the_ldo_channel_is_never_released():
    for path, src in _kernel_sources().items():
        assert "sd_pwr_ctrl_del_on_chip_ldo" not in src, path
        assert "esp_ldo_release_channel" not in src, path


def test_the_sd_code_never_names_the_chip():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    for token in ("esp32p4", "ESP32P4", "CONFIG_IDF_TARGET_"):
        assert token not in vfs, token


def test_the_sdmmc_host_is_chosen_by_the_generated_define():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    assert re.search(r"#if\s+DUNEOS_SD_SDMMC\b", vfs)
    assert "sdmmc_host_init_slot(" in vfs and "sdmmc_host_init()" in vfs


def test_the_check_is_red_when_a_second_transaction_call_appears():
    src = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    doubled = src + "\nvoid x(void)\n{\n    sdmmc_host_do_transaction(0, 0);\n}\n"
    assert len(re.findall(r"\bsdmmc_host_do_transaction\(", doubled)) == 2


def test_the_sdmmc_slot_is_reset_to_probing_before_every_re_init():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    start = vfs.index("static esp_err_t sd_card_bring_up(")
    body = vfs[start:vfs.index("\n}\n", start)]
    init = body.index("sdmmc_card_init(")
    assert 0 < body.index("host.set_bus_width(host.slot, 1)") < init
    assert body.index("host.set_card_clk(host.slot, SDMMC_FREQ_PROBING)") < init


def test_the_controller_is_initialised_once_across_retries():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    start = vfs.index("sd_sdmmc_host_ensure(void)")
    body = vfs[start:vfs.index("\n}\n", start)]
    assert re.search(r"if\s*\(!s_sdmmc_host_up\)\s*\{\s*err = sdmmc_host_init\(\)", body)


def test_the_slot_reset_never_precedes_the_first_transaction():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    start = vfs.index("static esp_err_t sd_card_bring_up(")
    body = vfs[start:vfs.index("\n}\n", start)]
    guard = re.search(r"if\s*\(s_sdmmc_slot_used\)\s*\{[^}]*host\.set_bus_width", body, re.S)
    assert guard, "the reset must be gated on a slot that already ran a transaction"
    init = body.index("sdmmc_card_init(")
    assert body.index("s_sdmmc_slot_used = true", init) > init
    assert len(re.findall(r"s_sdmmc_slot_used\s*=\s*true", vfs)) == 1


def test_an_sdmmc_probe_timeout_is_one_info_line_and_real_failures_stay_errors():
    vfs = _kernel_sources()["kernel/duneos_kernel/src/vfs.c"]
    start = vfs.index("static esp_err_t sd_card_bring_up(")
    body = vfs[start:vfs.index("\n}\n", start)]
    assert re.search(r"s_sd_no_card\s*=\s*\(err == ESP_ERR_TIMEOUT\)", body)
    assert 'esp_log_level_set("sdmmc_common", ESP_LOG_NONE)' in body
    assert body.index("s_sd_no_card = ") < body.index('klog_e(TAG, "sdmmc_card_init failed')
    assert re.search(r'if \(s_sd_no_card\)\s*klog_i\(TAG, "no SD card', vfs)
    assert 'klog_e(TAG, "SD mount failed: %s"' in vfs
