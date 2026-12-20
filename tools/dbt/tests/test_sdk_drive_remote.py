"""BALA-02 AC2: the drive-remote unit is pure — no allocation, no mutable file-scope state, no I/O
header. Read from the git index (LEG-38)."""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
SOURCE = "sdk/net/drive_remote.c"
HEADER = "sdk/net/include/duneos/drive_remote.h"


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode("utf-8")


def code(path):
    text = re.sub(r"/\*.*?\*/", "", blob(path), flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


@pytest.mark.parametrize("path", [SOURCE, HEADER])
def test_the_unit_never_allocates(path):
    assert not re.search(r"\b(malloc|calloc|realloc|free|strdup|aligned_alloc)\s*\(", code(path))


def test_the_unit_has_no_mutable_file_scope_state():
    text = code(SOURCE)
    for m in re.finditer(r"^(?!static\s+const\b)(static|extern)\b[^\n(]*[;=]", text, re.M):
        pytest.fail(f"non-const file-scope object: {m.group(0).strip()}")
    for m in re.finditer(r"^[A-Za-z_][\w\s\*]*\b(\w+)(\[[^\]]*\])?\s*(=[^;]*)?;", text, re.M):
        if not m.group(0).lstrip().startswith(("typedef", "static const", "const")):
            pytest.fail(f"file-scope object: {m.group(0).strip()}")


@pytest.mark.parametrize("path", [SOURCE, HEADER])
@pytest.mark.parametrize("header", ["sys/socket.h", "duneos/socket.h", "fcntl.h", "unistd.h", "stdio.h"])
def test_the_unit_includes_no_io_header(path, header):
    includes = re.findall(r'#\s*include\s*[<"]([^>"]+)[>"]', blob(path))
    assert header not in includes


def test_the_unit_reaches_no_network_or_file_call():
    text = code(SOURCE)
    for word in ("socket", "accept", "listen", "recv", "send", "select", "open", "read", "write", "close"):
        assert not re.search(rf"\b{word}\s*\(", text), word
