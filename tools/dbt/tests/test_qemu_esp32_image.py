"""tests/qemu/esp32/run_image.py --until-prompt: what it lets through and what it stops, on a stand-in for QEMU."""

import importlib.util
import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location("run_image", ROOT / "tests" / "qemu" / "esp32" / "run_image.py")
run_image = importlib.util.module_from_spec(spec)
spec.loader.exec_module(run_image)

BOOT = "ets Jul 29 2019 12:21:46\\nrst:0x1 (POWERON_RESET)\\n"
CRASH = "Guru Meditation Error: Core  0 panic'ed (IllegalInstruction)\\nrst:0xc (SW_CPU_RESET)\\n"
SYSBIN_AT = 0x190000
SYSBIN = b"the system image"


@pytest.fixture
def boot(tmp_path, monkeypatch):
    build = tmp_path / "build"
    (build / "partition_table").mkdir(parents=True)
    row = struct.Struct("<2sBBII16sI")
    (build / run_image.TABLE).write_bytes(row.pack(b"\xaa\x50", 0, 0, 0x10000, 0x180000, b"factory", 0)
                                          + row.pack(b"\xaa\x50", 1, 0x82, SYSBIN_AT, 0x200000, b"sysbin", 0)
                                          + b"\xeb\xeb" + b"\xff" * 30)
    (build / "config").mkdir()
    (build / "config" / "sdkconfig.h").write_text("#define CONFIG_ESPTOOLPY_FLASHMODE_DIO 1\n")
    (build / "duneos.bin").write_bytes(b"kernel")
    (build / "flash_args").write_text(f"--flash-size 4MB\n0x8000 {run_image.TABLE}\n0x10000 duneos.bin\n")
    (build / "sysbin.bin").write_bytes(SYSBIN)
    monkeypatch.setenv("TMPDIR", str(tmp_path))

    def run(serial, *args, image=("--sysbin", str(build / "sysbin.bin"))):
        emulator = tmp_path / "qemu"
        emulator.write_text(f"#!{sys.executable}\nimport sys, time\nsys.stdout.write('{serial}')\nsys.stdout.flush()\ntime.sleep(30)\n")
        emulator.chmod(0o755)
        monkeypatch.setattr(run_image.esp_idf, "find_qemu", lambda: emulator)
        return run_image.main([str(build), *image, "--seconds", "3", *args])

    run.build = build
    run.flash = lambda: next(tmp_path.glob("esp32-*/flash.bin")).read_bytes()
    return run


def test_the_prompt_is_a_pass(boot):
    assert boot(BOOT + "[/]$ ", "--until-prompt") == 0
    assert boot.flash()[SYSBIN_AT:].startswith(SYSBIN)
    assert boot.flash()[0x10000:].startswith(b"kernel")


def test_a_reset_is_a_failure_even_when_a_prompt_follows(boot, capsys):
    assert boot(BOOT + CRASH + "[/]$ ", "--until-prompt") == 1
    assert "reset during the start" in capsys.readouterr().err


def test_silence_is_a_failure(boot, capsys):
    assert boot(BOOT, "--until-prompt") == 1
    assert "no prompt in 3 s" in capsys.readouterr().err


def test_without_until_prompt_it_only_shows(boot):
    assert boot(BOOT + CRASH) == 0


def test_the_system_image_of_a_profile_is_packed_as_for_a_board(boot, monkeypatch):
    asked = []

    def pack(args):
        asked.append((args.profile["name"], args.board, args.image_only, args.no_init))
        (Path(args.out_dir) / "sysbin.bin").write_bytes(b"packed")

    monkeypatch.setattr(run_image.flashimg, "cmd_flashimg", pack)
    monkeypatch.setattr(run_image.system, "load_profile", lambda name: {"name": name, "board": "a-board"})
    assert boot(BOOT + "[/]$ ", "--until-prompt", image=("--profile", "a-profile")) == 0
    assert asked == [("a-profile", "a-board", True, False)]
    assert boot.flash()[SYSBIN_AT:].startswith(b"packed")


def test_an_image_that_reads_the_flash_on_four_lines_is_refused_by_name(boot, capsys):
    (boot.build / "config" / "sdkconfig.h").write_text("#define CONFIG_ESPTOOLPY_FLASHMODE_QIO 1\n")
    assert boot(BOOT + "[/]$ ", "--until-prompt") == 1
    assert "flash_read: dio" in capsys.readouterr().err
