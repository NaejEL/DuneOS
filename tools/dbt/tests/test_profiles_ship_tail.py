"""A profile that ships bala ships `tail` too: bala's live view is `tail -f /tmp/bala.live`.

Read from the git index (`git ls-files` + `git show :path`), never the working tree.
"""
import subprocess
from pathlib import Path

import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _profiles() -> dict[str, dict]:
    paths = _git("ls-files", "--", "profiles/*/profile.yaml").splitlines()
    return {p: expand_doc(yaml.safe_load(_git("show", f":{p}"))) for p in paths}


def _shipped(profile: dict) -> set[str]:
    return set(profile.get("apps_flash") or []) | set(profile.get("apps_sd") or [])


def test_the_m5_profiles_that_ship_bala_were_found():
    shipping = [p for p, prof in _profiles().items() if "bala" in _shipped(prof)]
    assert len(shipping) >= 3, shipping


_SHELLS = {"usb_shell", "uart_shell", "telnet_shell", "jtag_shell"}


def test_every_profile_that_ships_bala_ships_tail():
    for path, prof in _profiles().items():
        if "bala" in _shipped(prof):
            assert "tail" in _shipped(prof), f"{path} ships bala without tail"


def test_the_shell_profiles_were_found():
    shells = [p for p, prof in _profiles().items() if _shipped(prof) & _SHELLS]
    assert len(shells) >= 12, shells


def test_every_profile_that_ships_a_shell_ships_tail():
    for path, prof in _profiles().items():
        if _shipped(prof) & _SHELLS:
            assert "tail" in _shipped(prof), f"{path} ships a shell without tail"
