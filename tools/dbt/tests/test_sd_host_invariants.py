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
SLOT = "kernel/duneos_kernel/src/drivers/storage/sd_slot_sdmmc.c"
SLOT_SPI = "kernel/duneos_kernel/src/drivers/storage/sd_slot_spi.c"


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
    for call in ("sdmmc_host_do_transaction(", "duneos_sd_spi_command("):
        hits = [(p, m.start()) for p, s in sources.items() for m in re.finditer(
            r"(?<![\w])" + re.escape(call), s) if p in (SLOT, SLOT_SPI)]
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
    sources = _kernel_sources()
    vfs = "".join(sources[p] for p in ("kernel/duneos_kernel/src/vfs.c", SLOT, SLOT_SPI,
                                       "kernel/duneos_kernel/src/drivers/storage/sd_card.c",
                                       "kernel/duneos_kernel/src/drivers/storage/sd_spi.c"))
    for token in ("esp32p4", "ESP32P4", "CONFIG_IDF_TARGET_"):
        assert token not in vfs, token


def test_the_sdmmc_host_is_chosen_by_the_generated_define():
    sources = _kernel_sources()
    assert re.search(r"#if\s+defined\(DUNEOS_SD_SDMMC\)\s*&&\s*DUNEOS_SD_SDMMC\b", sources[SLOT])
    assert "!(defined(DUNEOS_SD_SDMMC) && DUNEOS_SD_SDMMC)" in sources[SLOT_SPI]
    assert "sdmmc_host_init_slot(" in sources[SLOT] and "sdmmc_host_init()" in sources[SLOT]


def test_only_the_sdmmc_slot_calls_esp_idfs_card_code():
    """The SPI boards run DuneOS's own card driver; ESP-IDF's stays behind the Guition's slot."""
    used = {p for p, s in _kernel_sources().items()
            if re.search(r"\b(?:sdmmc|sdspi|spi_bus|spi_device)_\w+\s*\(|sdmmc_cmd\.h|driver/s(?:pi|d)", s)}
    assert used == {SLOT}


def test_the_check_is_red_when_a_second_transaction_call_appears():
    src = _kernel_sources()[SLOT]
    doubled = src + "\nvoid x(void)\n{\n    sdmmc_host_do_transaction(0, 0);\n}\n"
    assert len(re.findall(r"\bsdmmc_host_do_transaction\(", doubled)) == 2


def test_the_sdmmc_slot_is_rebuilt_before_a_re_init_and_never_reset_in_place():
    slot = _kernel_sources()[SLOT]
    start = slot.index("int duneos_sd_slot_open(")
    body = slot[start:slot.index("\n}\n", start)]
    assert re.search(r"if\s*\(s_slot_used\)\s*\{\s*err = sdmmc_host_deinit_slot\(", body)
    assert body.index("sdmmc_host_deinit_slot(") < body.index("host_ensure()") < body.index("sdmmc_card_init(")
    assert "set_card_clk" not in body and "set_bus_width" not in body
    assert len(re.findall(r"s_slot_used\s*=\s*true", slot)) == 1


def test_no_flag_remembers_a_controller_the_driver_may_have_deleted():
    slot = _kernel_sources()[SLOT]
    start = slot.index("host_ensure(void)")
    body = slot[start:slot.index("\n}\n", start)]
    assert body.startswith("host_ensure(void)\n{\n    if (s_up) return ESP_OK;")
    assert body.index("err = sdmmc_host_init();") < body.index("sdmmc_host_init_slot(")


def test_an_sdmmc_probe_timeout_is_one_info_line_and_real_failures_stay_errors():
    sources = _kernel_sources()
    slot = sources[SLOT]
    start = slot.index("int duneos_sd_slot_open(")
    body = slot[start:slot.index("\n}\n", start)]
    assert re.search(r"s_empty\s*=\s*\(err == ESP_ERR_TIMEOUT\)", body)
    assert 'esp_log_level_set("sdmmc_common", ESP_LOG_NONE)' in body
    assert "if (!s_empty) klog_e(TAG, \"sdmmc_card_init failed" in body
    vfs = sources["kernel/duneos_kernel/src/vfs.c"]
    assert re.search(r'if \(duneos_sd_slot_empty\(\)\)\s*klog_i\(TAG, "no SD card', vfs)
    assert 'if (!duneos_sd_slot_empty()) klog_e(TAG, "SD mount failed: %d"' in vfs


def test_a_remount_replaces_a_mount_whose_card_stopped_answering():
    sources = _kernel_sources()
    vfs = sources["kernel/duneos_kernel/src/vfs.c"]
    remount = vfs[vfs.index("int duneos_vfs_sd_remount(void)"):]
    remount = remount[:remount.index("\n}\n")]
    assert re.search(r"#if DUNEOS_SD_SDMMC\s*if \(s_sd_mounted && s_card && "
                     r"s_card->status\(s_card\) != 0\)\s*sd_unmount_locked\(\);\s*#endif",
                     remount)
    gone = vfs[vfs.index("bool duneos_vfs_sd_card_gone(void)"):]
    assert vfs.rindex("#if DUNEOS_SD_SDMMC", 0, vfs.index("bool duneos_vfs_sd_card_gone(void)")) > 0
    assert "s_card->status(s_card)" in gone[:gone.index("\n}\n")]
    ctl = sources["kernel/duneos_kernel/src/drivers/storage/drv_sdctl.c"]
    assert re.search(r"#if DUNEOS_SD_SDMMC\s*if \(op == SD_ADMIN_REMOUNT && st\.mounted && "
                     r"duneos_vfs_sd_card_gone\(\)\)\s*st\.mounted = false;\s*#endif", ctl)


def test_ls_reports_a_readdir_error_and_exits_nonzero():
    path = "apps/system/bin/ls/ls.c"
    sha = _git("ls-files", "-s", "--", path).split()[1]
    src = _strip(_git("cat-file", "blob", sha))
    loop = src[src.index("while ((ent = readdir(dir)) != NULL)"):src.index("closedir(dir)")]
    assert "if (errno != 0) err(resolved, errno);" in loop and "g_failed = 1" in src
    assert src.count("if (g_failed) duneos_exit(LS_EXIT_FAIL);") == 2
