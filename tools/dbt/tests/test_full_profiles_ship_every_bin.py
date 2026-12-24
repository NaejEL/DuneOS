"""A `*-full` profile ships every system command: each directory under
apps/system/bin must be in `apps_flash` or `apps_sd` of every profile whose
name ends in `-full`, so a new bin cannot be forgotten (SHOTS-01: `shot` was).

Reads tracked content from the git index only.
"""

import subprocess
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


SERIAL_DEPLOY_BINS = {"rx", "rb", "stty", "sha256sum"}   # a board with no USB file transfer carries them


def usb_transfer(cfg: dict) -> bool:
    usb = cfg.get("usb") or {}
    return "mtp" in usb or "msc" in usb


def _system_bins() -> set[str]:
    return {Path(p).parts[3] for p in _git("ls-files", "--", "apps/system/bin").splitlines()
            if len(Path(p).parts) > 4 and Path(p).name == "duneos.yaml"}


def _full_profiles() -> list[str]:
    return sorted(Path(p).parts[1] for p in _git("ls-files", "--", "profiles").splitlines()
                  if p.endswith("/profile.yaml") and Path(p).parts[1].endswith("-full"))


def test_there_is_a_full_profile_and_bins():
    assert _full_profiles()
    assert "shot" in _system_bins()


@pytest.mark.parametrize("profile", _full_profiles())
def test_full_profile_ships_every_system_bin(profile):
    data = expand_doc(yaml.safe_load(_git("show", f":profiles/{profile}/profile.yaml")))
    shipped = set(data.get("apps_flash") or []) | set(data.get("apps_sd") or [])
    board = data["board"]
    cfg = yaml.safe_load(_git("show", f":boards/{board}/board.yaml"))
    cfg = cfg.get("board", cfg) or {}
    psram = cfg.get("psram_size_mb", 0)
    wanted = _system_bins() - (set() if psram else {"sh"})   # sh needs PSRAM (ADR 074)
    wanted -= set() if cfg.get("companions") else {"companion"}   # companion needs a companion chip (ADR 076)
    if usb_transfer(cfg):
        wanted -= SERIAL_DEPLOY_BINS
    missing = sorted(wanted - shipped)
    assert not missing, f"{profile} does not ship: {missing}"
