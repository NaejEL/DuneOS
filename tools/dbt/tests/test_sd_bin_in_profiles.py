"""The SD card's commands ship in every image of a board with an SD slot.

/init.yaml.safe shares the flash /bin with the normal boot (flashimg.py), so
listing them in `apps_flash` is what puts them in the recovery shell's reach too.
A profile with an empty `apps_flash` (the devkit bring-up profiles) is left alone.
Reads profiles/*/profile.yaml and boards/*/board.yaml from the git index (LEG-38).
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts  # noqa: E402

SD_COMMANDS = ("lsblk", "mount", "umount", "mkfs.vfat")
MUST_NAME = ("cardputer-recovery", "t-embed-recovery")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _tracked(path):
    return yaml.safe_load(_git("show", f":{path}"))


def _profiles():
    out = {}
    for path in _git("ls-files", "--", "profiles").splitlines():
        parts = path.split("/")
        if len(parts) == 3 and parts[2] == "profile.yaml":
            out[parts[1]] = expand_doc(_tracked(path))
    return out


def _board(name):
    data = _tracked(f"boards/{name}/board.yaml")
    return data.get("board", data)


def _missing_sd(profiles):
    missing = []
    for name, prof in sorted(profiles.items()):
        apps = prof.get("apps_flash") or []
        if not apps or not board_facts.has_sd(_board(prof["board"])):
            continue
        if not set(SD_COMMANDS) <= set(apps):
            missing.append(name)
    return missing


def test_every_sd_profile_lists_them():
    assert _missing_sd(_profiles()) == []


def test_the_recovery_profiles_are_covered():
    profiles = _profiles()
    for name in MUST_NAME:
        assert name in profiles, name
        assert profiles[name]["apps_flash"], name
        assert board_facts.has_sd(_board(profiles[name]["board"])), name
        assert set(SD_COMMANDS) <= set(profiles[name]["apps_flash"]), name


def test_the_guard_is_not_vacuous():
    profiles = _profiles()
    covered = [n for n, p in profiles.items()
               if p.get("apps_flash") and board_facts.has_sd(_board(p["board"]))]
    assert len(covered) >= 9, covered


def test_the_guard_goes_red_without_one_of_them():
    profiles = _profiles()
    victim = profiles["cardputer-recovery"]
    victim["apps_flash"] = [a for a in victim["apps_flash"] if a != "umount"]
    assert _missing_sd(profiles) == ["cardputer-recovery"]


def test_the_devkits_and_the_slotless_board_are_left_alone():
    profiles = _profiles()
    assert "umount" not in (profiles["kincony-a16-default"].get("apps_flash") or [])
    assert not board_facts.has_sd(_board(profiles["kincony-a16-default"]["board"]))
    assert _missing_sd(profiles) == []


@pytest.mark.parametrize("name", MUST_NAME)
def test_the_recovery_image_carries_the_commands(name):
    for cmd in SD_COMMANDS:
        assert (REPO_ROOT / f"apps/system/bin/{cmd}/duneos.yaml").is_file()
        assert cmd in _profiles()[name]["apps_flash"]
