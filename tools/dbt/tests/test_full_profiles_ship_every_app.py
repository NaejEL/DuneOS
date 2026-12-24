"""FULL-01 — a `*-full` profile ships EVERY app of the repo that runs on its
board, so the next new app cannot be forgotten (`tone`, AUDIO-01, shipped in no
profile and the board test could not run).

"Runs on its board" is dbt's own verdict, not a parallel one: the capability
resolver (`capabilities.unavailable`, what `dbt system check` refuses on) and the
manifest `requires:` check (`requires.unmet`). Two facts neither can see are
declared in EXCLUDED, each with its reason. Everything is read from the git
index (LEG-38), never the working tree.
"""

import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import requires  # noqa: E402
from dbt.capabilities import unavailable  # noqa: E402


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _yaml_at(path: str) -> dict:
    return yaml.safe_load(_git("show", f":{path}")) or {}


def _is_fixture(name: str) -> bool:
    return name.startswith(("test_", "qemu_", "posixts_"))


# Not shipped by a full profile even where the capability logic says it runs.
FIXTURE_REASON = "test or QEMU fixture: no user runs it, the gates do"
EXCLUDED = {
    "uart_shell": "alternative console shell: full boots usb_shell (BRICK-01 recovery path)",
    "telnetd": "alternative console shell: a network login service of cardputer-net",
    "jtag_shell": "alternative console shell: needs a usb_jtag board",
    "poll_smoke": "board check for poll(), side-loaded with `dbt deploy` and deleted after the run",
    "ap_smoke": "board check for the soft-AP, side-loaded with `dbt deploy` and deleted after the run",
    "rx": "serial deploy tool: only a board with a UART console and no USB file transfer carries it",
    "rb": "serial deploy tool: only a board with a UART console and no USB file transfer carries it",
    "stty": "serial deploy tool: only a board with a UART console and no USB file transfer carries it",
    "sha256sum": "serial deploy tool: only a board with a UART console and no USB file transfer carries it",
}
# Producers of /dev/input/event0 for one board topology: the marker capability
# `input` has no board key, so dbt cannot tell a keyboard board from a button one.
# The buttons are not here: the kernel arms them from interrupts (ADR 069).
INPUT_PRODUCERS = {"kb_iomatrix": "keyboard_matrix"}





def _manifests() -> dict[str, dict]:
    out = {}
    for p in _tracked("apps"):
        if Path(p).name == "duneos.yaml":
            m = _yaml_at(p)
            if m.get("name"):
                out[m["name"]] = m
    return out


MANIFESTS = _manifests()
FULL_PROFILES = sorted(p for p in _tracked("profiles")
                       if p.endswith("/profile.yaml")
                       and Path(p).parent.name.endswith("-full"))


def _board_cfg(board: str) -> dict:
    return _yaml_at(f"boards/{board}/board.yaml")


def _facts(board_cfg: dict) -> dict:
    return board_cfg.get("board", board_cfg)


def runnable(board: str) -> dict[str, str]:
    """name -> '' for every app a full profile of `board` must ship."""
    cfg = _board_cfg(board)
    facts = _facts(cfg)
    out = {}
    for name, m in sorted(MANIFESTS.items()):
        if _is_fixture(name) or name in EXCLUDED:
            continue
        if name == "sh" and not _facts(cfg).get("psram_size_mb"):
            continue   # SCRIPT-04: sh is a PSRAM-board capability (ADR 074)
        if unavailable(m.get("capabilities"), cfg, m.get("optional_capabilities")):
            continue
        if requires.unmet(m, cfg):
            continue
        fact = INPUT_PRODUCERS.get(name)
        if fact and not (facts.get(fact) or cfg.get(fact)):
            continue
        out[name] = ""
    return out


def test_there_is_a_full_profile_per_board_family():
    boards = {_yaml_at(p)["board"] for p in FULL_PROFILES}
    assert "m5stack-cardputer" in boards
    assert "lilygo-t-embed-cc1101" in boards


def test_the_runnable_set_is_not_vacuous():
    run = runnable("m5stack-cardputer")
    assert {"tone", "launcher", "usb_shell", "ls", "snake"} <= set(run)
    assert "tone" not in runnable("kincony-A16")
    assert "tvbgone" in runnable("lilygo-t-embed-cc1101")
    assert "tvbgone" in run
    assert "subghz" in runnable("lilygo-t-embed-cc1101")
    assert "subghz" not in run


@pytest.mark.parametrize("path", FULL_PROFILES)
def test_full_profile_ships_every_runnable_app(path):
    prof = expand_doc(_yaml_at(path))
    shipped = set(prof.get("apps_flash", [])) | set(prof.get("apps_sd", []))
    missing = sorted(set(runnable(prof["board"])) - shipped)
    assert not missing, (
        f"{path} does not ship {len(missing)} app(s) that run on "
        f"{prof['board']}: {', '.join(missing)}. Add each to apps_sd (apps_flash "
        f"only when boot-critical), or to EXCLUDED here with its reason.")


@pytest.mark.parametrize("path", FULL_PROFILES)
def test_full_profile_ships_nothing_that_cannot_run(path):
    prof = expand_doc(_yaml_at(path))
    cfg = _board_cfg(prof["board"])
    wrong = []
    for name in prof.get("apps_flash", []) + prof.get("apps_sd", []):
        m = MANIFESTS.get(name)
        if m is None or unavailable(m.get("capabilities"), cfg,
                                    m.get("optional_capabilities")) \
                or requires.unmet(m, cfg):
            wrong.append(name)
    assert not wrong, f"{path} ships apps this board cannot run: {wrong}"
