"""The `infrared` app: portable input only, and its own distinct glyph.

Reads tracked sources from the git index only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SIBLINGS = ("tvbgone", "subghz", "nfc")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def test_infrared_reads_intents_never_key_codes():
    src = _git("show", ":apps/user/infrared/infrared.c")
    code = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    assert not re.search(r"\bKEY_[A-Z0-9_]+", code), "infrared must dispatch on INPUT_INTENT_*"
    assert "INPUT_INTENT_" in code


def test_infrared_keeps_its_own_glyph():
    glyphs = {n: _git("show", f":apps/user/{n}/icon.svg") for n in ("infrared", *SIBLINGS)}
    assert len(set(glyphs.values())) == len(glyphs), "infrared shares a radio app's icon"
