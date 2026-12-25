"""PORT-P4-11 AC10 and AC11: the Guition's profile keeps a way into ROM download over USB, and
`dbt deploy` finds its card by itself.

Board, profile and init file are the tracked ones (the git index through `expand_doc`'s sibling
helpers), mutated copies under tmp_path for the refusals.
"""

import copy
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, flashimg, profile_groups, sdtarget, system  # noqa: E402
from dbt.sdtarget import Inputs, MtpDevice  # noqa: E402
from dbt.tests.profile_index import _git, tracked_groups_root  # noqa: E402,F401

BOARD = "guition-jc4880p443c"
PROFILE = "guition-jc4880p443c-default"
SERIAL = "TEST-SERIAL-FROM-MAC"


def _tracked(path: str) -> dict:
    return yaml.safe_load(_git("show", f":{path}"))


@pytest.fixture(scope="module")
def board_cfg():
    return _tracked(f"boards/{BOARD}/board.yaml")


@pytest.fixture()
def profile():
    return copy.deepcopy(_tracked(f"profiles/{PROFILE}/profile.yaml"))


def test_the_tracked_profile_satisfies_the_recovery_rule(profile, board_cfg):
    assert system.recovery_path_error(profile, board_cfg) is None


def test_losing_restart_always_on_usb_shell_is_refused(profile, board_cfg):
    for entry in profile["init_flash"]:
        if entry["path"] == "/bin/usb_shell.dap":
            entry["restart"] = "no"
    why = system.recovery_path_error(profile, board_cfg)
    assert why and "usb_shell" in why and "restart: always" in why


def test_a_profile_without_usb_shell_in_init_is_refused(profile, board_cfg):
    profile["init_flash"] = [e for e in profile["init_flash"]
                             if e["path"] != "/bin/usb_shell.dap"]
    assert system.recovery_path_error(profile, board_cfg)


def test_reboot_leaving_apps_flash_is_refused(profile, board_cfg):
    profile["apps_flash"] = [{"group": "cli-core", "exclude": ["reboot"]}
                             if isinstance(a, dict) and a.get("group") == "cli-core" else a
                             for a in profile["apps_flash"]]
    why = system.recovery_path_error(profile, board_cfg)
    assert why and "reboot" in why


def test_the_safe_image_starts_usb_shell(board_cfg):
    assert flashimg.safe_init_app(board_cfg) == "usb_shell"


def test_the_board_has_the_two_consoles_of_its_two_modes(board_cfg):
    assert capabilities.board_has_usb_cdc(board_cfg)
    assert capabilities.board_has_usb_serial_jtag(board_cfg)
    assert capabilities.board_owns_usb_with_tinyusb(board_cfg)


def test_a_board_that_only_has_tinyusb_has_no_usb_serial_jtag_console():
    cfg = {"board": {"usb": {"mode": "otg", "cdc": {"enabled": True}}}}
    assert not capabilities.board_has_usb_serial_jtag(cfg)


def test_the_boot_services_start_usb_shell_always_and_jtag_shell_once():
    text = _git("show", f":boards/{BOARD}/init.yaml")
    services = yaml.safe_load(text)["services"]
    assert services[0] == {"path": "/bin/usb_shell.dap", "restart": "always"}
    assert {"path": "/bin/jtag_shell.dap", "restart": "no"} in [
        {"path": s["path"], "restart": str(s["restart"]).lower().replace("false", "no")}
        for s in services[1:]]


def test_the_profile_keeps_both_shells_in_flash(profile):
    apps = profile_groups.apps_flash(profile)
    assert "usb_shell" in apps and "jtag_shell" in apps and "reboot" in apps


GUITION_MTP = MtpDevice(3, 17, 0x303A, 0x4DAE, SERIAL)
OTHER_BOARD = MtpDevice(3, 18, 0x303A, 0x4DAE, "A0B1C2D3E4F5")


def test_the_guition_is_selected_with_no_argument_when_it_is_alone():
    choice = sdtarget.resolve_target(None, "", Inputs(mtp_devices=[GUITION_MTP]))
    assert choice.kind == "mtp" and choice.device == GUITION_MTP
    assert choice.device.serial == SERIAL


def test_a_second_duneos_board_is_refused_with_a_list():
    choice = sdtarget.resolve_target(None, "", Inputs(mtp_devices=[GUITION_MTP, OTHER_BOARD]))
    assert choice.refusal
    assert SERIAL in choice.refusal and "A0B1C2D3E4F5" in choice.refusal


def test_the_guition_serial_picks_it_beside_another_board():
    choice = sdtarget.resolve_target(None, SERIAL, Inputs(mtp_devices=[GUITION_MTP, OTHER_BOARD]))
    assert choice.device == GUITION_MTP


def test_the_board_declares_the_vid_and_pid_the_tools_select_on(board_cfg):
    usb = board_cfg["board"]["usb"]
    assert (usb["vid"], usb["pid"]) == (sdtarget.DEVICE_ID_VID, sdtarget.DEVICE_ID_PID)


def _config_lines(text: str) -> list[str]:
    return [ln for ln in text.splitlines() if ln.startswith("CONFIG_")]


def test_the_commissioning_builds_are_reachable_through_dbt_and_match_the_overlay():
    """AC14 B1/B2: each commissioning build is a `--net-tune` variant (its own build directory)
    whose lines are the ones the documented overlay holds."""
    from dbt import kernel

    overlay = _git("show", ":kconfig/sdkconfig.usb-fallback")
    assert _config_lines(overlay) == ["CONFIG_DUNEOS_USB_COMMISSION=y"]
    expected = {
        "usb-fallback": ["CONFIG_DUNEOS_USB_COMMISSION=y"],
        "usb-fallback-detached": ["CONFIG_DUNEOS_USB_COMMISSION=y",
                                  "CONFIG_DUNEOS_USB_COMMISSION_DETACHED=y"],
        "usb-fallback-watchdog": ["CONFIG_DUNEOS_USB_COMMISSION=y",
                                  "CONFIG_DUNEOS_USB_COMMISSION_DETACHED=y",
                                  "CONFIG_DUNEOS_USB_COMMISSION_NO_TIMER=y"],
    }
    for name, lines in expected.items():
        rel, env = kernel.net_tune_overlay(name)
        assert rel == f"tests/board/net_tune/{name}.defaults"
        assert env == {kernel.NET_TUNE_ENV: rel}
        body = _git("show", f":{rel}")
        assert _config_lines(body) == lines
        assert f"--net-tune {name}" in body
        assert f"--net-tune {name}" in overlay


def test_the_s3_keeps_its_half_word_mode_mask_and_only_the_p4_driver_keeps_a_reason():
    """AC7: the ESP32-S3 kernels stay byte for byte, so the mask they compile is the old one."""
    header = _git("show", ":kernel/duneos_kernel/include/duneos/usb_boot_mode.h")
    assert "#ifdef DUNEOS_USB_BOOT_REASONS\n#define DUNEOS_USB_BOOT_MODE_MASK   0x000000FFu\n" \
           "#else\n#define DUNEOS_USB_BOOT_MODE_MASK   0x0000FFFFu\n#endif" in header
    driver = _git("show", ":kernel/duneos_kernel/src/drivers/usb/drv_usb.c")
    assert "#ifdef DUNEOS_USB_OTG_PHY\n#define DUNEOS_USB_BOOT_REASONS 1\n#endif" in driver


def test_the_commissioning_watchdog_variant_needs_the_detached_option():
    kconfig = _git("show", ":kernel/duneos_kernel/Kconfig")
    block = kconfig[kconfig.index("config DUNEOS_USB_COMMISSION_NO_TIMER"):]
    assert "depends on DUNEOS_USB_COMMISSION_DETACHED" in block.split("\nconfig ")[0]


def test_the_retired_usb_experiment_overlays_are_neither_offered_nor_accepted():
    """The three overlays name Kconfig options that no longer exist: nothing builds them."""
    import pytest
    from dbt import kernel

    retired = {"usb-fallback-fifo", "usb-fallback-ep0fix", "usb-fallback-cachefix"}
    assert kernel.NET_TUNE_RETIRED == retired
    assert not retired & set(kernel.net_tune_variants())
    assert "usb-fallback" in kernel.net_tune_variants()
    for name in retired:
        with pytest.raises(SystemExit) as err:
            kernel.net_tune_overlay(name)
        assert name not in str(err.value).split("Known:")[1]
