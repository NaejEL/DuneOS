"""On DuneOS's scheduler the first C code of the chip is ESP-IDF's, unless the environment asks for DuneOS's own: that start
has a build directory of its own, and a directory configured with one start is never turned into the other."""
import re
import subprocess
from pathlib import Path

import pytest

from dbt import kernel

ROOT = Path(__file__).resolve().parents[3]
CMAKE = "platform/esp_idf/sched/freertos/CMakeLists.txt"


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(ROOT), "show", f":{path}"], capture_output=True, text=True,
                          check=True).stdout


def _configured(tmp_path: Path, own: int | None) -> Path:
    if own is not None:
        (tmp_path / "build.ninja").write_text(f"  DEFINES = -DA=1 -DDUNEOS_OWN_CHIP_START={own} -DB\n", encoding="utf-8")
    return tmp_path


def test_the_start_of_esp_idf_is_the_default_and_the_own_one_needs_the_variable_set_to_1():
    cmake = _index(CMAKE)
    chosen = re.search(r'if\("\$ENV\{DUNEOS_OWN_CHIP_START\}" STREQUAL "1"\)(.*?)else\(\)(.*?)endif\(\)\n', cmake, re.S)
    assert chosen, "the choice is no longer made by DUNEOS_OWN_CHIP_START"
    own, idf = chosen.groups()
    assert "DUNEOS_OWN_CHIP_START=1" in own and "rtos_chip_start0" in own
    assert "FATAL_ERROR" in own and "CONFIG_SPIRAM" in own
    assert "DUNEOS_OWN_CHIP_START=0" in idf and "-u rtos_start_core" in idf and "rtos_chip_start0" not in idf


def test_no_tracked_file_names_the_old_variable():
    found = subprocess.run(["git", "-C", str(ROOT), "grep", "--cached", "-l", "DUNEOS_" + "IDF_CHIP_START"],
                           capture_output=True, text=True)
    assert found.stdout == ""


def test_each_start_has_a_build_directory_of_its_own():
    assert kernel.dsched_variant(None, False) == "dsched"
    assert kernel.dsched_variant(None, True) == "dsched-own"
    assert kernel.dsched_variant("conformance", True) == "dsched-own-conformance"
    assert kernel.dsched_variant("conformance", False) == "dsched-conformance"


def test_the_environment_variable_chooses_only_with_1(monkeypatch):
    monkeypatch.delenv(kernel.OWN_CHIP_START_ENV, raising=False)
    assert not kernel.own_chip_start()
    for value, own in (("1", True), ("0", False), ("", False), ("yes", False)):
        monkeypatch.setenv(kernel.OWN_CHIP_START_ENV, value)
        assert kernel.own_chip_start() is own


def test_a_directory_reports_the_start_it_was_configured_with(tmp_path):
    assert kernel.configured_chip_start(_configured(tmp_path, None)) is None
    assert kernel.configured_chip_start(_configured(tmp_path, 1)) is True
    assert kernel.configured_chip_start(_configured(tmp_path, 0)) is False


@pytest.mark.parametrize("have, asked", [(1, False), (0, True)])
def test_a_directory_is_never_turned_into_the_other_start(tmp_path, have, asked):
    with pytest.raises(SystemExit) as refused:
        kernel.check_chip_start(_configured(tmp_path, have), asked)
    assert "delete this one" in str(refused.value)


@pytest.mark.parametrize("have, asked", [(1, True), (0, False), (None, True), (None, False)])
def test_a_directory_of_the_same_start_or_not_yet_configured_is_accepted(tmp_path, have, asked):
    kernel.check_chip_start(_configured(tmp_path, have), asked)


def test_one_line_says_which_start_the_image_has_and_that_the_own_one_does_not_run_yet(tmp_path):
    own = kernel.chip_start_line(_configured(tmp_path, 1), True)
    assert "own" in own and "does not run on a real ESP32-S3" in own
    (tmp_path / "build.ninja").write_text("-DDUNEOS_OWN_CHIP_START=0\n", encoding="utf-8")
    idf = kernel.chip_start_line(tmp_path, False)
    assert "cpu_start.c" in idf and "does not run" not in idf
