"""HAL-LL-01 AC2 — `dbt deps report` prints the driver archives and the hal_*.c objects.

The command is the existing one with more rows. The map is built in tmp_path, so the test
reads no build output.
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builddir, deps  # noqa: E402

MAP = """Linker script and memory map

.iram0.text     0x40374404     0x1000
 .iram1.1       0x40374408       0x40 esp-idf/esp_hal_ledc/libesp_hal_ledc.a(ledc_hal_iram.c.obj)
 .iram1.2       0x40374448       0x20 esp-idf/esp_driver_gpio/libesp_driver_gpio.a(gpio.c.obj)
.flash.text     0x42000020    0x10000
 .text.a        0x42000020      0x100 esp-idf/esp_driver_ledc/libesp_driver_ledc.a(ledc.c.obj)
 .text.b        0x42000120       0x80 esp-idf/esp_driver_ledc/libesp_driver_ledc.a(ledc.c.obj)
 .text.adc      0x420001a0       0x30 esp-idf/esp_adc/libesp_adc.a(adc_oneshot.c.obj)
 .text.pwm      0x420001d0       0x90 esp-idf/duneos_kernel/libduneos_kernel.a(hal_pwm.c.obj)
 .text.i2c      0x42000260       0x70 esp-idf/duneos_kernel/libduneos_kernel.a(hal_i2c.c.obj)
 .text.other    0x420002d0       0x10 esp-idf/duneos_kernel/libduneos_kernel.a(supervisor.c.obj)
 .text.lwip     0x420002e0       0x20 esp-idf/lwip/liblwip.a(hal_lookalike.c.obj)
.dram0.bss      0x3fc98918     0x100
 .bss.ledc      0x3fc98918       0x18 esp-idf/esp_driver_ledc/libesp_driver_ledc.a(ledc.c.obj)
"""


def rows_of(text):
    parsed = deps.parse_map(text)
    return parsed, deps.by_basename(deps.per_archive(parsed))


def test_the_driver_archives_are_the_driver_hal_and_adc_ones(tmp_path):
    (tmp_path / "x.map").write_text(MAP)
    _rows, merged = rows_of((tmp_path / "x.map").read_text())
    assert deps.driver_archives(merged) == [
        "libesp_adc.a", "libesp_driver_gpio.a", "libesp_driver_ledc.a", "libesp_hal_ledc.a"]


def test_the_hal_objects_are_the_kernel_archive_members_named_hal(tmp_path):
    (tmp_path / "x.map").write_text(MAP)
    parsed, _merged = rows_of((tmp_path / "x.map").read_text())
    assert deps.hal_objects(parsed) == {
        "hal_pwm": {"flash": 0x90, "dram": 0, "iram": 0},
        "hal_i2c": {"flash": 0x70, "dram": 0, "iram": 0}}


def test_the_rows_carry_each_region_of_an_archive(tmp_path):
    (tmp_path / "x.map").write_text(MAP)
    parsed, merged = rows_of((tmp_path / "x.map").read_text())
    lines = deps.format_driver_rows(parsed, merged)
    by_name = {line.split()[0]: line.split()[1:] for line in lines if line.startswith("  lib") or line.startswith("  hal_")}
    assert by_name["libesp_driver_ledc.a"] == [str(0x180), str(0x18), "0"]
    assert by_name["libesp_hal_ledc.a"] == ["0", "0", str(0x40)]
    assert by_name["hal_pwm"] == [str(0x90), "0", "0"]
    assert "hal_lookalike" not in " ".join(lines)


def test_the_report_command_prints_those_rows(tmp_path, monkeypatch, capsys):
    board_dir = tmp_path / "boards" / "bench"
    board_dir.mkdir(parents=True)
    (board_dir / "board.yaml").write_text("board:\n  cpu: esp32s3\n")
    build = tmp_path / "build-bench"
    build.mkdir()
    (build / "duneos.map").write_text(MAP)
    monkeypatch.setattr(builddir, "kernel_build_dir", lambda board: build)

    def stop(_explicit):
        raise SystemExit(0)

    monkeypatch.setattr(deps, "idf_tree", stop)
    with pytest.raises(SystemExit):
        deps.run_report(tmp_path, "bench", None)
    out = capsys.readouterr().out
    assert "esp_driver_*, esp_hal_* and esp_adc archives" in out
    assert "libesp_driver_ledc.a" in out
    assert "hal_*.c objects of libduneos_kernel.a" in out
    assert "hal_pwm" in out
