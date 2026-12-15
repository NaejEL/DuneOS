"""DEPLOY-01 — the libmtp backend imports and describes its structures without libmtp."""
import ctypes
import ctypes.util
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import mtp_libmtp, sdtarget  # noqa: E402


def _no_libmtp(monkeypatch):
    def refuse(*a, **k):
        raise OSError("libmtp.so.9: cannot open shared object file")

    monkeypatch.setattr(ctypes.util, "find_library", lambda name: None)
    monkeypatch.setattr(ctypes, "CDLL", refuse)
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.setattr(sdtarget, "_provider", None)


def test_modules_import_and_detect_reports_a_missing_libmtp(monkeypatch):
    _no_libmtp(monkeypatch)
    with pytest.raises(sdtarget.LibmtpMissing) as exc:
        mtp_libmtp.LibmtpProvider().detect()
    assert "libmtp" in str(exc.value)


def test_mtp_without_libmtp_exits_with_an_install_hint(monkeypatch):
    _no_libmtp(monkeypatch)
    from dbt import cli, system
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", {}))
    monkeypatch.setattr(system, "_app_map", lambda: {})
    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "deploy", "--mtp"])
    assert isinstance(exc.value.code, str)
    assert "libmtp" in exc.value.code and "install" in exc.value.code


def test_windows_says_to_use_a_card_reader_or_the_msc_build(monkeypatch):
    monkeypatch.setattr(sys, "platform", "win32")
    with pytest.raises(sdtarget.LibmtpMissing) as exc:
        mtp_libmtp.load_library()
    assert "libmtp" in str(exc.value) and "usb.msc" in str(exc.value)


def test_the_structures_match_libmtp():
    from ctypes import (POINTER, c_char_p, c_int, c_long, c_uint8, c_uint16, c_uint32,
                        c_uint64)
    assert mtp_libmtp.Entry._fields_ == [
        ("vendor", c_char_p), ("vendor_id", c_uint16), ("product", c_char_p),
        ("product_id", c_uint16), ("device_flags", c_uint32)]
    assert mtp_libmtp.Raw._fields_ == [
        ("device_entry", mtp_libmtp.Entry), ("bus_location", c_uint32), ("devnum", c_uint8)]
    assert mtp_libmtp.F._fields_ == [
        ("item_id", c_uint32), ("parent_id", c_uint32), ("storage_id", c_uint32),
        ("filename", c_char_p), ("filesize", c_uint64), ("modificationdate", c_long),
        ("filetype", c_int), ("next", POINTER(mtp_libmtp.F))]
