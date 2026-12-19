"""The `infrared` app: portable input only, and the two apps it replaced are
gone from everything that ships or builds them.

Reads tracked sources from the git index only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
RETIRED = ("ir_read", "ir_remote")
# History, specs and ADRs keep naming what they described at the time.
HISTORY = ("CHANGELOG.md", "specs/", "docs/adr/", ".knowledge/", "project/")
RETIRED_DIRS = tuple(f"apps/user/{n}/" for n in RETIRED)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_text():
    for path in _git("ls-files").splitlines():
        if path.startswith(HISTORY + RETIRED_DIRS) or path.endswith("test_infrared_app.py"):
            continue
        if path.endswith((".png", ".jpg", ".ico", ".dr", ".sqlite", ".bin", ".ttf")):
            continue
        try:
            yield path, _git("show", f":{path}")
        except (subprocess.CalledProcessError, UnicodeDecodeError):
            continue


def test_infrared_reads_intents_never_key_codes():
    src = _git("show", ":apps/user/infrared/infrared.c")
    code = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    assert not re.search(r"\bKEY_[A-Z0-9_]+", code), "infrared must dispatch on INPUT_INTENT_*"
    assert "INPUT_INTENT_" in code


def test_retired_ir_apps_are_named_nowhere_that_ships_or_builds():
    hits = [path for path, text in _tracked_text()
            if re.search(r"`ir_(?:read|remote)`|apps/user/ir_(?:read|remote)", text)]
    assert not hits, f"retired apps still referenced in {hits}"
