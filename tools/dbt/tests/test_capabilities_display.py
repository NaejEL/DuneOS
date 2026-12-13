"""DUP-02 AC9 — the `display` capability pulls the shared ST7789 command layer
(ADR 043) into every app that links libst7789, include directory and all.

Entered through dbt.capabilities and dbt.builder directly (never tools/dbt.py,
which bootstraps a venv). The board dict is built here; no generated file is
read.
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities  # noqa: E402
from dbt.builder import source_include_dir  # noqa: E402

SDK = REPO_ROOT / "sdk"


def _board(driver):
    return {"board": {"name": "testboard", "cpu": "esp32s3",
                      "display": {"driver": driver}}}


def test_st7789_resolves_dispatcher_backend_and_shared_unit():
    got = capabilities.resolve(["display"], _board("st7789"), SDK)
    assert got == [SDK / "display" / "libdisp.c",
                   SDK / "display" / "libst7789.c",
                   REPO_ROOT / "lib" / "st7789" / "st7789_seq.c"]


def test_the_shared_units_include_dir_reaches_the_compile_line():
    got = capabilities.resolve(["display"], _board("st7789"), SDK)
    incs = {source_include_dir(p) for p in got} - {None}
    want = REPO_ROOT / "lib" / "st7789" / "include"
    assert want in incs
    assert (want / "duneos" / "st7789_seq.h").is_file()


def test_only_the_st7789_driver_names_the_shared_unit():
    assert set(capabilities.CAPABILITY_MAP["display"]["driver_units"]) == {"st7789"}
