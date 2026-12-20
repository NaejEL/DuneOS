"""NET-RAM-01 AC20 — the board scripts of the network ledger are safe to run unattended.

A script under tests/board/net_ram_*.yaml or tests/board/net_tune/** never names the
known-networks file, a credential, or a command that drives a motor, a bus, a pin or the
speaker. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

FORBIDDEN = ("known.yaml", "psk", "passphrase", "i2c", "gpio", "bala", "motor", "/dev/dsp",
             "tone", "play")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _scripts() -> list[str]:
    return [p for p in _git("ls-files", "tests/board").splitlines()
            if re.fullmatch(r"tests/board/net_ram_[^/]+\.yaml", p)
            or p.startswith("tests/board/net_tune/")]


def audit(text: str) -> list[str]:
    lowered = text.lower()
    return [word for word in FORBIDDEN if word in lowered]


def test_the_audit_sees_the_variants_and_the_board_scripts():
    """Guard against a vacuous audit (LEG-38)."""
    scripts = _scripts()
    assert sum(1 for p in scripts if p.startswith("tests/board/net_tune/")) >= 13
    assert any(re.fullmatch(r"tests/board/net_ram_[^/]+\.yaml", p) for p in scripts)


def test_no_script_names_a_credential_a_bus_a_pin_or_a_sound():
    offenders = {p: audit(_git("show", f":{p}")) for p in _scripts()}
    offenders = {p: words for p, words in offenders.items() if words}
    assert not offenders, offenders


def test_the_audit_catches_each_forbidden_word():
    """The negative case: a script naming any of them is refused."""
    for word in FORBIDDEN:
        assert word in audit(f"cat /etc/{word} now")
    assert audit("ap_smoke net-ram-test --open") == []
