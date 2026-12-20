"""APP-DATA-01 — the board script is a pure data-lookup probe.

It never touches the balancing app, audio, radio credentials or WiFi state: the
script is run unattended on shared bench boards. Reads the git index (LEG-38).
"""

import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import shell  # noqa: E402

SCRIPT = "tests/board/app-data-01.yaml"
FORBIDDEN = ("bala", "motor", "/dev/dsp", "tone", "known.yaml", "psk", "passphrase")


def _script() -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{SCRIPT}"],
                          capture_output=True, text=True, check=True).stdout


def test_the_script_names_none_of_the_forbidden_things():
    text = _script().lower()
    assert [word for word in FORBIDDEN if word in text] == []


def test_the_script_is_a_valid_shell_script_with_both_sections(tmp_path):
    copy = tmp_path / "app-data-01.yaml"
    copy.write_text(_script())
    steps = shell.parse_script(copy)
    commands = [s["command"] for s in steps if s["kind"] == "run"]
    assert "test_share greeting.txt" in commands
    assert "test_share nope.txt" in commands
    assert "ls /share/test_share" in commands
    assert any(c.startswith("echo override > /sd/share/test_share/") for c in commands)
    assert any(c.startswith("rm /sd/share/test_share/") for c in commands)
    missing = next(s for s in steps if s["kind"] == "run" and s["command"].endswith("nope.txt"))
    assert missing["status"] == 1
    assert any(rx.pattern == "^error: -2$" for rx in missing["expect"])
