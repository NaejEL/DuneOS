"""LINUX-05A — `gpio`, `i2c` and `battery` are gone: no profile, board file, board script or string
that `dbt` sends to a board names one in command position.

Tracked content is read from the git index (LEG-38): `git add` before running the suite. No `.md`
file is read. One board script is exempt by name: the one that types the old names to prove 127.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

RETIRED = ("gpio", "i2c", "battery")
EXEMPT = {"tests/board/linux-05a-hardware.yaml"}
SCANNED = ("profiles", "boards", "tests/board", "tools/dbt")
_NAMES = "|".join(RETIRED)

# `command: gpio get 4`, also after `;`, `&&`, `||` or a pipe inside the line.
_COMMAND_LINE = re.compile(r"^\s*(?:-\s*)?(?:command|run|cmd):\s*(.*)$")
_AFTER_SEPARATOR = re.compile(r"(?:;|&&|\|\||\||\(|`|\{)\s*")
# A shell script line, or a YAML list item naming an app: `- gpio`.
_SCRIPT_LINE = re.compile(rf"^\s*(?:{_NAMES})(?:\s|$)")
_LIST_ITEM = re.compile(rf"^\s*-\s*['\"]?(?:{_NAMES})['\"]?\s*(?:#.*)?$")
_FLOW_LIST = re.compile(r"\[([^\]]*)\]")
_DAP_PATH = re.compile(rf"(?:^|[/\s'\"])(?:{_NAMES})\.dap\b")
# A string a Python module sends to a board: "gpio get 4", 'i2c scan 0'.
_SENT_STRING = re.compile(rf"""["'](?:[^"']*[;&|(]\s*)?(?:{_NAMES})\s+\w""")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _words(command: str) -> list[str]:
    command = command.strip().strip("'\"")
    parts = [command] + _AFTER_SEPARATOR.split(command)
    return [p.split()[0] for p in parts if p.split()]


def offences(path: str, text: str) -> list[str]:
    """The lines of one file that name a retired command where a command is typed."""
    hits = []
    for n, line in enumerate(text.splitlines(), 1):
        found = False
        m = _COMMAND_LINE.match(line)
        if m and any(w in RETIRED for w in _words(m.group(1))):
            found = True
        if path.endswith(".sh") and _SCRIPT_LINE.match(line):
            found = True
        if path.endswith((".yaml", ".yml")):
            if _LIST_ITEM.match(line):
                found = True
            # A `when:` list in a group file names capabilities, `i2c` among them.
            for flow in ([] if path.startswith("profiles/groups/")
                         else _FLOW_LIST.finditer(line)):
                if any(w.strip().strip("'\"") in RETIRED for w in flow.group(1).split(",")):
                    found = True
            if _DAP_PATH.search(line):
                found = True
        if path.endswith(".py") and _SENT_STRING.search(line):
            found = True
        if found:
            hits.append(f"{path}:{n}: {line.strip()[:80]}")
    return hits


def _scanned_files() -> list[str]:
    files = []
    for f in _git("ls-files", *SCANNED).split("\n"):
        if not f or f.endswith(".md") or f in EXEMPT:
            continue
        if f.startswith("tools/dbt/tests/"):
            continue
        if f.endswith((".yaml", ".yml", ".sh")) or (f.startswith("tools/dbt/") and f.endswith(".py")):
            files.append(f)
    return files


def test_the_scan_sees_profiles_boards_and_board_scripts():
    files = _scanned_files()
    assert any(f.startswith("profiles/") for f in files)
    assert any(f.startswith("boards/") for f in files)
    assert any(f.startswith("tests/board/") for f in files)
    assert any(f.startswith("tools/dbt/") for f in files)
    assert "tests/board/linux-05a-hardware.yaml" not in files


def test_no_old_command_is_typed_in_the_tree():
    hits = []
    for f in _scanned_files():
        hits += offences(f, _git("show", f":{f}"))
    assert not hits, "\n".join(hits[:20])


def test_the_three_commands_are_gone_and_the_new_ones_are_there():
    tracked = set(_git("ls-files", "apps/system/bin").split("\n"))
    for gone in RETIRED:
        assert not [f for f in tracked if f.startswith(f"apps/system/bin/{gone}/")], gone
    for name in ("gpioinfo", "gpioget", "gpioset", "i2cget", "i2cset", "i2ctransfer", "i2c_watch"):
        assert f"apps/system/bin/{name}/duneos.yaml" in tracked, name


def test_the_exempt_script_is_tracked_and_does_type_the_old_names():
    text = _git("show", ":tests/board/linux-05a-hardware.yaml")
    assert offences("tests/board/linux-05a-hardware.yaml", text)


def test_self_proof_the_gate_catches_a_command_and_lets_the_sysfs_path_through(tmp_path):
    bad = tmp_path / "script.yaml"
    bad.write_text("steps:\n  - kind: run\n    command: gpio get 4\n")
    assert offences("script.yaml", bad.read_text())
    ok = tmp_path / "ok.yaml"
    ok.write_text("steps:\n  - kind: run\n    command: cat /sys/class/power_supply/battery/capacity\n")
    assert not offences("ok.yaml", ok.read_text())


def test_self_proof_each_form_is_caught():
    assert offences("a.yaml", "    command: ls; i2c scan 0\n")
    assert offences("a.yaml", "    command: 'battery'\n")
    assert offences("a.yaml", "- {group: cli-core, exclude: [iw, gpio, edit]}\n")
    assert offences("a.yaml", "  - battery\n")
    assert offences("a.sh", "gpio info\n")
    assert offences("a.py", 'send("i2c read 0 0x68 1")\n')
    assert offences("a.yaml", "  apps_flash: [ls, gpio]\n")
    assert offences("a.yaml", "  apps_flash: ['ls', \"i2c\"]\n")
    assert offences("a.yaml", "  - path: /bin/gpio.dap\n")
    assert offences("a.yaml", "    command: (gpio info)\n")
    assert offences("a.yaml", "    command: echo $(i2c scan 0)\n")
    assert offences("a.py", "send('ls; gpio info')\n")
    assert not offences("a.yaml", "  apps_flash: [ls, gpioget]\n")
    assert not offences("a.yaml", "  - path: /bin/gpioget.dap\n")
    assert not offences("a.py", "send('ls; gpioinfo')\n")
    assert not offences("a.yaml", "  - battery_daemon\n")
    assert not offences("a.yaml", "    command: gpioget -c gpiochip0 4\n")
    assert not offences("a.yaml", "    command: cat /sys/class/power_supply/battery/status\n")


def test_companion_keeps_its_pending_marker_under_data_and_makes_the_directory_first():
    text = _git("show", ":apps/system/bin/companion/companion.c")
    assert '#define PENDING_PATH     FWUPD_PENDING_PATH' in text
    assert '#define FWUPD_PENDING_PATH "/data/companion/pending"' in _git("show", ":apps/system/bin/companion/fwupd_core.h")
    apply_body = text[text.index("static int cmd_apply"):]
    assert apply_body.index('mkdir("/data/companion"') < apply_body.index("open(PENDING_PATH")
    for old in ("/fwupd.pending", "/companion.pending"):
        offenders = [f for f in _git("ls-files", "apps", "kernel", "sdk", "tools", "boards",
                                     "tests", "libdune").splitlines()
                     if f.endswith((".c", ".h", ".py", ".yaml", ".sh"))
                     and old in _git("show", f":{f}") and not f.startswith("tools/dbt/tests/")]
        assert not offenders, (old, offenders)
