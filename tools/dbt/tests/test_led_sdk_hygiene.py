"""LED-01 AC8 — sdk/led/ is pure: no float, no heap, no writable data, one naming scheme.

The objects are compiled into tmp_path with the host compiler the C suite uses;
nothing reads a build artefact (LEG-38).
"""

import re
import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
LED = REPO_ROOT / "sdk" / "led"
LEDFX = REPO_ROOT / "lib" / "ledfx"
SOURCES = sorted(LED.glob("*.c")) + sorted(LEDFX.glob("*.c"))
HEADERS = sorted((LED / "include" / "duneos").glob("led*.h"))
INCLUDES = [f"-I{LED / 'include'}", f"-I{REPO_ROOT / 'lib/ledstrip/include'}",
            f"-I{REPO_ROOT / 'kernel/duneos_kernel/include'}",
            f"-I{REPO_ROOT / 'sdk/ui/include'}"]

needs_cc = pytest.mark.skipif(
    any(shutil.which(tool) is None for tool in ("gcc", "nm", "size")),
    reason="host gcc, nm and size are required")


def _strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_the_sdk_has_sources_and_headers():
    assert len(SOURCES) >= 9 and len(HEADERS) >= 3


def test_no_float_or_double_anywhere():
    for path in SOURCES + HEADERS:
        text = path.read_text()
        assert not re.search(r"\b(float|double)\b", text), path.name


def test_no_heap_calls():
    for path in SOURCES + HEADERS:
        text = _strip_comments(path.read_text())
        assert not re.search(r"\b(malloc|calloc|realloc|free)\s*\(", text), path.name


@needs_cc
@pytest.mark.parametrize("src", SOURCES, ids=lambda p: p.name)
def test_object_has_no_writable_data_and_only_led_symbols(src, tmp_path):
    obj = tmp_path / (src.stem + ".o")
    subprocess.run(["gcc", "-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-c",
                    "-D_POSIX_C_SOURCE=200809L", *INCLUDES, str(src), "-o", str(obj)],
                   check=True)
    out = subprocess.run(["nm", "--defined-only", str(obj)], check=True,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        _addr, kind, name = line.split()
        assert kind not in ("B", "b", "D", "d", "C", "G", "g", "S", "s"), f"{src.name}: {line}"
        if kind in ("T", "R", "V", "W"):
            assert name.startswith("led_"), f"{src.name}: public symbol {name}"


@needs_cc
def test_the_const_data_of_the_sdk_fits_its_budget(tmp_path, capsys):
    """AC14: tables and built-in palettes together, measured on the host objects
    (the arrays are byte-for-byte the target's; the target figure is in the PR)."""
    total = 0
    for src in SOURCES:
        obj = tmp_path / (src.stem + ".o")
        subprocess.run(["gcc", "-std=c17", "-Os", "-c", "-D_POSIX_C_SOURCE=200809L", *INCLUDES,
                        str(src), "-o", str(obj)], check=True)
        out = subprocess.run(["size", "-A", str(obj)], check=True,
                             capture_output=True, text=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[0].startswith((".rodata", ".data.rel.ro")):
                total += int(parts[1])
    with capsys.disabled():
        print(f"\nsdk/led const data: {total} B")
    assert 0 < total <= 2048


def test_public_declarations_use_the_led_prefix_and_types_end_in_t():
    for path in HEADERS:
        text = _strip_comments(path.read_text())
        for name in re.findall(r"\}\s*(\w+)\s*;", text):
            assert name.startswith("led_") and name.endswith("_t"), f"{path.name}: {name}"
        for name in re.findall(r"^\s*#define\s+(\w+)", text, flags=re.M):
            assert name.startswith("LED_") or name.startswith("DUNEOS_"), f"{path.name}: {name}"
        for decl in re.findall(r"^(?:const\s+)?[\w\s\*]+?\b(\w+)\s*\([^;{]*\)\s*;", text, flags=re.M):
            assert decl.startswith("led_"), f"{path.name}: {decl}"


def test_read_only_pointer_parameters_are_const():
    # An input buffer named in/src/frame16/stops/palette is never taken non-const.
    for path in HEADERS:
        text = _strip_comments(path.read_text())
        for param in re.findall(r"(?<!const )\b(led_\w+_t)\s*\*\s*(stops|src|palette|frame16)\b", text):
            pytest.fail(f"{path.name}: {param[1]} is read only and must be const")
