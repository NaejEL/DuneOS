"""The ESP32-S3 test images: the ROM loader's format, dbt's way to them, and what the board session accepts."""
import importlib.util
import struct
from pathlib import Path

import pytest

from dbt.constants import DUNEOS_ROOT
from dbt.toolchain import _esp_image, esp_idf


def _elf(entry, segments):
    head = 52 + 32 * len(segments)
    ph, body = b"", b""
    for addr, data in segments:
        ph += struct.pack("<8I", 1, head + len(body), addr, addr, len(data), len(data) + 64, 5, 4)
        body += data
    ident = b"\x7fELF\x01\x01\x01" + b"\0" * 9
    return ident + struct.pack("<HHIIIIIHHHHHH", 2, 94, 1, entry, 52, 0, 0, 52, 32, len(segments), 0, 0, 0) + ph + body


def test_image_format():
    image = _esp_image.make_image(_elf(0x40378414, [(0x40378000, b"code!"), (0x3FCA0000, b"data")]))
    assert image[:2] == b"\xe9\x02" and struct.unpack_from("<I", image, 4)[0] == 0x40378414
    assert struct.unpack_from("<H", image, 12)[0] == 9 and image[23] == 0
    assert struct.unpack_from("<II", image, 24) == (0x40378000, 8) and image[32:40] == b"code!\0\0\0"
    assert struct.unpack_from("<II", image, 40) == (0x3FCA0000, 4) and image[48:52] == b"data"
    checksum = 0xEF
    for b in b"code!data":
        checksum ^= b
    assert len(image) % 16 == 0 and image[-1] == checksum


@pytest.mark.parametrize("addr", [0x42000000, 0x3C000000, 0x3FCD7E00, 0x40370000])
def test_a_segment_outside_the_free_sram_is_refused(addr):
    with pytest.raises(_esp_image.ImageError, match="outside the SRAM"):
        _esp_image.make_image(_elf(0x40378000, [(addr, b"1234")]))


def test_every_source_of_every_image_exists():
    for image, sources in _esp_image.IMAGES.items():
        for s in _esp_image.COMMON + sources:
            assert (DUNEOS_ROOT / s).is_file(), (image, s)


@pytest.mark.parametrize("argv, image", [([], "bare"), (["--conformance"], "clauses"), (["--conformance=contract"], "contract")])
def test_ram_builds_the_named_image_and_no_kernel(argv, image, monkeypatch):
    from dbt import cli, kernel
    built = []
    monkeypatch.setattr(kernel, "ensure_board", lambda console=None: "m5stack-cardputer")
    monkeypatch.setattr(kernel, "run_bspgen", lambda board, console=None: True)
    monkeypatch.setattr(kernel, "get_board_plugin", lambda: (esp_idf, "xtensa-esp32s3", "esp32s3", {}))
    monkeypatch.setattr(esp_idf, "find_toolchain_root", lambda: Path("/nonexistent-idf"))
    monkeypatch.setattr(esp_idf, "write_toolchain_path_marker", lambda root: None)
    monkeypatch.setattr(esp_idf, "build_kernel", lambda *a, **k: pytest.fail("a kernel build"))
    monkeypatch.setattr(esp_idf, "build_ram_image", lambda d, name: built.append((d.name, name)) or 0)
    cli.main(["flash", "kernel", "--ram", "--build-only", *argv])
    assert built == [(f"build-m5stack-cardputer.ram-{image}", image)]


def test_the_load_never_writes_flash_and_never_resets_afterwards(monkeypatch, tmp_path):
    (tmp_path / "image.bin").write_bytes(b"x")
    calls = []
    monkeypatch.setattr(esp_idf, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(esp_idf.subprocess, "run", lambda cmd: calls.append(cmd) or type("R", (), {"returncode": 0}))
    assert esp_idf.load_ram_image(tmp_path, "/dev/x", 460800, ["--before", "no-reset", "--after", "no-reset"]) == 0
    assert calls[0][-2:] == ["load-ram", str(tmp_path / "image.bin")] and "--no-stub" in calls[0]
    assert not any("write" in str(a) or "erase" in str(a) or "efuse" in str(a) for a in calls[0][:-1])


@pytest.fixture(scope="module")
def session():
    path = DUNEOS_ROOT / "tests" / "board" / "esp32s3" / "session.py"
    spec = importlib.util.spec_from_file_location("s3_session", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


GOOD = ("image contract, built now\r\ncore 0: PRID 0000cdcd\r\ncore 1: PRID 0000abab\r\nok   lock\r\n"
        "contract PASSED (0)\r\n")


def test_the_session_accepts_a_good_log_and_names_what_is_wrong(session):
    assert session.problems(GOOD, "contract") == []
    assert session.problems(GOOD.replace("core 1: PRID", ""), "contract") == ["no register line of core 1"]
    assert "FAIL core 1 line 461: x" in session.problems(GOOD + "FAIL core 1 line 461: x\n", "contract")
    assert "a fault or hang report" in session.problems(GOOD + "=== HANG REPORT ===\n", "contract")
    assert "no verdict" in session.problems(GOOD.replace("PASSED", "PASS"), "contract")


def test_the_session_touches_only_the_board_on_the_given_usb_port(session):
    from dbt.serial_ports import PortRecord
    cardputer = PortRecord("/dev/ttyACM0", vid=0x303A, pid=0x4DAE, location="3-2:1.0")
    other = PortRecord("/dev/ttyACM1", vid=0x303A, pid=0x4DAE, location="3-4:1.0")
    assert session.board_at("3-2", [other, cardputer]) is cardputer
    assert session.board_at("3-5", [other, cardputer]) is None
