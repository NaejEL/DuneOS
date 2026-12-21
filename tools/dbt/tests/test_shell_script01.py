"""SCRIPT-01: the shell manifests keep the stack ceilings, and every reader of
a typed line goes through the one shared continuation path. Read from the git
index (never the working tree); behaviour is covered by the host C suites."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

# stack_size before SCRIPT-01, per shell manifest.
BASELINE = {
    "apps/system/usb_shell/duneos.yaml": 11264,
    "apps/system/uart_shell/duneos.yaml": 20480,
    "apps/system/telnet_shell/duneos.yaml": 12288,
    "apps/system/jtag_shell/duneos.yaml": 20480,
    "apps/user/g_shell/duneos.yaml": 20480,
}
USB_SHELL_CEILING = 12288
TELNET_SHELL_CEILING = 12288
MAX_GROWTH = 1024


def _tracked_text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _stack_size(path):
    m = re.search(r"^stack_size:\s*(\d+)", _tracked_text(path), flags=re.M)
    assert m, f"{path}: no stack_size"
    return int(m.group(1))


def test_no_shell_stack_grows_past_the_allowance():
    for path, before in BASELINE.items():
        assert _stack_size(path) <= before + MAX_GROWTH, path


def test_resident_shells_stay_under_their_ceilings():
    assert _stack_size("apps/system/usb_shell/duneos.yaml") <= USB_SHELL_CEILING
    assert _stack_size("apps/system/telnet_shell/duneos.yaml") <= TELNET_SHELL_CEILING


def test_every_line_reader_feeds_the_shared_block_accumulator():
    for path in ("apps/system/shell_core/shell_core.c", "apps/user/g_shell/g_shell.c"):
        src = _tracked_text(path)
        assert "shell_feed(" in src, path
        assert "SHELL_PROMPT2" in src, path
        assert "exec_line(" not in src.replace("shell_feed(", ""), path


def test_every_new_limit_is_a_named_macro():
    script = _tracked_text("apps/system/shell_core/shell_script.h")
    wait = _tracked_text("apps/system/shell_core/shell_wait.h")
    complete = _tracked_text("apps/system/shell_core/shell_complete.h")
    for name, text in (("SHELL_FUNC_MAX", script), ("SHELL_FUNC_BYTES_MAX", script),
                       ("SHELL_NEST_DEPTH_MAX", wait), ("SHELL_PROMPT2", complete)):
        assert re.search(rf"^#define\s+{name}\b", text, flags=re.M), name
