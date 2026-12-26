"""SPEC-release-01 criterion 12 — the two release profiles, read from the git
index (LEG-38)."""

import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]

PROFILES = {
    "cardputer-release": ("m5stack-cardputer", "cardputer-full"),
    "t-embed-release": ("lilygo-t-embed-cc1101", "t-embed-gfx"),
}
# `recover` is the screen the supervisor shows when the app that should be there cannot be
# restarted (ADR 031 addendum): it must be in flash, since the SD may be what failed.
USER_ALLOWED = {"splash", "launcher", "settings", "wifi", "bqinfo", "bqprov", "recover"}
# A developer tool, not boot-critical: the CardPuter image has 24 free blocks
# against a 26-block margin with it (flash minimal, assets on SD).
# `evtest` and `wpa_cli` (diagnostics) leave the CardPuter image for the blocks recover takes in flash.
# `edit` (EDIT-01) ships on the SD card of the -full profiles; a release image
# leaves it out until the owner decides to spend flash on it.
# The network commands ship on the SD card of the -full profiles; a release image carries no
# network service and no configuration file, and keeps its flash margin.
NET_COMMANDS = {"hostapd_cli", "ifup", "ifdown", "wget", "login", "passwd"}   # login and passwd serve telnetd, which only cardputer-net ships
# start-stop-daemon: Q3 of SHELL-RUN-01 — release images keep their flash for the shell itself; `&` covers a serial shell.
# rx, rb, stty, sha256sum: serial deploy tools, carried only by a board with a UART console and no USB file transfer.
SERIAL_DEPLOY = {"rx", "rb", "stty", "sha256sum"}
# LINUX-05A Q2: the release images carry gpioget, gpioset and i2ctransfer; the rest is for the card.
SD_ONLY_TOOLS = {"gpioinfo", "i2cget", "i2cset", "i2c_watch"}
FLASH_EXEMPT = {"cardputer-release": {"shot", "edit", "evtest", "wpa_cli", "sh", "start-stop-daemon"} | NET_COMMANDS | SD_ONLY_TOOLS | SERIAL_DEPLOY,
                "t-embed-release": {"edit", "start-stop-daemon"} | NET_COMMANDS | SD_ONLY_TOOLS | SERIAL_DEPLOY}
REQUIRED = {"launcher", "splash", "settings", "reboot", "usbmode"}


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def tracked_yaml(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return yaml.safe_load(git("cat-file", "blob", sha))


@pytest.fixture(scope="module")
def system_apps():
    paths = [p for p in git("ls-files", "apps/system").split()
             if p.endswith("/duneos.yaml")]
    assert len(paths) > 30, paths
    return {tracked_yaml(p)["name"] for p in paths}


@pytest.mark.parametrize("name", sorted(PROFILES))
def test_the_profile_targets_its_board_and_has_no_sd_part(name):
    profile = expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))
    assert profile["name"] == name
    assert profile["board"] == PROFILES[name][0]
    assert not profile.get("apps_sd") and not profile.get("init_sd")


@pytest.mark.parametrize("name", sorted(PROFILES))
def test_the_profile_ships_the_essentials(name):
    apps = set(expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))["apps_flash"])
    assert REQUIRED <= apps, sorted(REQUIRED - apps)


@pytest.mark.parametrize("name", sorted(PROFILES))
def test_every_flash_app_is_a_system_app_or_an_allowed_user_app(name, system_apps):
    apps = expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))["apps_flash"]
    stray = [a for a in apps if a not in system_apps and a not in USER_ALLOWED]
    assert not stray, f"{name} ships user apps that belong in the catalogue: {stray}"


@pytest.mark.parametrize("name", sorted(PROFILES))
def test_every_boot_service_is_one_the_validated_profile_starts(name):
    profile = expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))
    reference = expand_doc(tracked_yaml(f"profiles/{PROFILES[name][1]}/profile.yaml"))
    validated = {(e["path"], e.get("restart", "no"), e.get("after"))
                 for e in reference["init_flash"]}
    mine = {(e["path"], e.get("restart", "no"), e.get("after"))
            for e in profile["init_flash"]}
    assert mine and mine <= validated, sorted(mine - validated)
    services = {e["path"].removeprefix("/bin/").removesuffix(".dap")
                for e in profile["init_flash"]}
    assert services <= set(profile["apps_flash"])


@pytest.mark.parametrize("name", sorted(PROFILES))
def test_every_shell_command_under_apps_system_bin_is_in_the_flash_image(name):
    commands = {tracked_yaml(p)["name"]
                for p in git("ls-files", "apps/system/bin").split()
                if p.endswith("/duneos.yaml")}
    assert len(commands) > 25, commands
    apps = set(expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))["apps_flash"])
    board = expand_doc(tracked_yaml(f"profiles/{name}/profile.yaml"))["board"]
    cfg = tracked_yaml(f"boards/{board}/board.yaml")
    cfg = cfg.get("board", cfg) or {}
    no_companion = set() if cfg.get("companions") else {"companion"}   # ADR 076
    missing = commands - apps - FLASH_EXEMPT.get(name, set()) - no_companion
    assert not missing, sorted(missing)
