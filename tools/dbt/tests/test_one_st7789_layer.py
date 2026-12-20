"""DUP-02 — one ST7789 command layer in the tree, not two.

Reads the git index, never the working tree (LEG-38). `git add` before running
the suite, or you measure the previous tree.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

UNIT_DIR = "lib/st7789/"
UNIT_SOURCE = "lib/st7789/st7789_seq.c"
UNIT_HEADER = "lib/st7789/include/duneos/st7789_seq.h"

EXPECTED_CALLERS = {
    "kernel/duneos_kernel/src/drivers/display/st7789_hw.c",
    "sdk/display/libst7789.c",
}

# Assembled from pieces so this file is not itself a hit for its own searches.
COMMANDS = ("SWRESET", "SLPIN", "SLPOUT", "NORON", "INVOFF", "INVON", "DISPON",
            "CASET", "RASET", "RAMWR", "MADCTL", "COLMOD", "RAMCTRL")
PREFIX = "ST" + "7789_"
CALLS = tuple(PREFIX.lower() + "seq_" + n + "(" for n in ("init", "window"))

ALLOWED_INCLUDES = {"stddef.h", "stdint.h", "stdbool.h", "errno.h", "string.h",
                    "stdlib.h", "limits.h", "duneos/st7789_seq.h"}


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode(errors="replace")


@pytest.fixture(scope="module")
def index():
    out = {}
    for line in git("ls-files", "-s").splitlines():
        meta, _, path = line.partition("\t")
        _mode, sha, _stage = meta.split()
        if path.endswith((".c", ".h")):
            out[path] = sha
    return out


@pytest.fixture(scope="module")
def blob(index):
    def read(path):
        assert path in index, f"{path} is not a tracked .c/.h file"
        return git("cat-file", "blob", index[path])
    return read


def test_the_unit_is_one_source_and_one_header(index):
    in_unit = sorted(p for p in index if p.startswith(UNIT_DIR))
    assert in_unit == sorted([UNIT_SOURCE, UNIT_HEADER])


@pytest.mark.parametrize("path", [UNIT_SOURCE, UNIT_HEADER])
def test_the_unit_includes_nothing_but_libc_and_itself(path, blob):
    found = re.findall(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', blob(path), re.MULTILINE)
    assert found or path == UNIT_HEADER
    for inc in found:
        assert inc in ALLOWED_INCLUDES, f"{path} includes {inc}"


def test_the_unit_reports_errors_as_int_errno(blob):
    src = blob(UNIT_SOURCE)
    assert "-EINVAL" in src
    for fn in ("init", "invert", "sleep_in", "sleep_out", "window"):
        assert re.search(r"^int\s+st7789_seq_" + fn + r"\s*\(", src, re.MULTILINE)


@pytest.mark.parametrize("name", COMMANDS)
def test_a_command_byte_is_defined_once_in_the_unit(name, index, blob):
    pattern = re.compile(r"#\s*define\s+" + PREFIX + name + r"\s+0[xX][0-9A-Fa-f]+")
    definers = sorted(p for p in index
                      if not p.startswith("tests/host/") and pattern.search(blob(p)))
    assert definers == [UNIT_HEADER]


def test_the_sequence_and_window_have_exactly_two_callers(index, blob):
    callers = sorted(p for p in index
                     if p.endswith(".c") and not p.startswith(("tests/host/", UNIT_DIR))
                     and any(c in blob(p) for c in CALLS))
    assert set(callers) == EXPECTED_CALLERS


def test_the_kernel_and_the_capability_compile_the_unit():
    cmake = git("show", ":kernel/duneos_kernel/sources.cmake")
    assert "lib/st7789/st7789_seq.c" in cmake
    assert "lib/st7789/include" in git("show", ":kernel/duneos_kernel/CMakeLists.txt")
    caps = git("show", ":tools/dbt/capabilities.py")
    assert "lib/st7789/st7789_seq.c" in caps


def test_no_tracked_file_cites_a_line_of_st7789_hw():
    pattern = re.compile(r"st7789_hw\.c:[0-9]")
    offenders = []
    for line in git("ls-files", "-s").splitlines():
        meta, _, path = line.partition("\t")
        sha = meta.split()[1]
        if path.startswith((".knowledge/", "specs/")) \
                or path == "tools/dbt/tests/test_one_st7789_layer.py":
            continue
        if not path.endswith((".md", ".c", ".h", ".py", ".yaml", ".yml", ".txt", ".cmake")):
            continue
        for n, text in enumerate(git("cat-file", "blob", sha).splitlines(), 1):
            if pattern.search(text):
                offenders.append(f"{path}:{n}")
    assert not offenders, offenders
