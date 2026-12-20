"""sdk/control stays a pure library: no allocation, no writable static, no I/O header, and
every function its header declares is defined. Reads the git index (LEG-38)."""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
HEADER = "sdk/control/include/duneos/control.h"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _strip(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


@pytest.fixture(scope="module")
def sources():
    paths = [p for p in _git("ls-files", "sdk/control").splitlines() if p.endswith(".c")]
    assert paths, "sdk/control has no tracked .c file"
    return {p: _strip(_git("show", f":{p}")) for p in paths}


@pytest.fixture(scope="module")
def header():
    return _strip(_git("show", f":{HEADER}"))


def test_no_allocation(sources):
    for path, text in sources.items():
        hit = re.search(r"\b(malloc|calloc|realloc|free)\s*\(", text)
        assert not hit, f"{path} calls {hit.group(1)}"


def test_no_writable_file_scope_static(sources):
    for path, text in sources.items():
        depth = 0
        for line in text.splitlines():
            if depth == 0 and re.match(r"\s*static\b", line) and "(" not in line:
                assert re.match(r"\s*static\s+const\b", line), f"{path}: {line.strip()}"
            depth += line.count("{") - line.count("}")


@pytest.mark.parametrize("name", ["fcntl.h", "unistd.h", "stdio.h", "duneos/gfx.h"])
def test_no_io_header(sources, name):
    for path, text in sources.items():
        assert not re.search(rf'#\s*include\s*[<"]{re.escape(name)}[>"]', text), \
            f"{path} includes {name}"


def test_the_header_declares_every_block(header):
    for block in ("ctl_lpf", "ctl_slew", "ctl_pid", "ctl_pi", "ctl_comp", "ctl_kalman",
                  "ctl_deadzone", "ctl_sfb", "ctl_lqr_dare", "ctl_clampf", "ctl_headroom"):
        assert block in header, block


def test_every_declared_function_is_defined(sources, header):
    declared = set(re.findall(r"^[A-Za-z_][\w \*]*?\b(ctl_\w+)\s*\([^;{]*\)\s*;", header,
                              re.M | re.S))
    assert len(declared) >= 20, declared
    body = "\n".join(sources.values())
    for name in sorted(declared):
        assert re.search(rf"^[A-Za-z_][\w \*]*?\b{name}\s*\([^;]*?\)\s*\{{", body,
                         re.M | re.S), f"{name} is declared and not defined"


def test_every_state_struct_has_a_reset(header):
    for struct, reset in (("ctl_lpf_t", "ctl_lpf_reset"), ("ctl_slew_t", "ctl_slew_reset"),
                          ("ctl_pid_t", "ctl_pid_reset"), ("ctl_pi_t", "ctl_pi_reset"),
                          ("ctl_comp_t", "ctl_comp_reset"), ("ctl_kalman_t", "ctl_kalman_reset")):
        assert struct in header and reset in header, (struct, reset)
