"""PSRAM-EXEC-01 — `dbt flash kernel --psram-exec` (AC4, AC5).

The toolchain plugin is a recorder: nothing builds, nothing flashes, and the
project's own CLI is entered through `dbt.cli.main`, never `tools/dbt.py`.
"""

import os
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, kernel, sdkconfig_check  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

ENV = "DUNEOS_PSRAM_EXEC"


class _Plugin:
    def __init__(self):
        self.builds = []
        self.flashes = []
        self.env_seen = []

    def find_toolchain_root(self):
        return Path("/idf")

    def build_kernel(self, board_dir, build_dir, port, sdkconfig=None):
        self.env_seen.append(os.environ.get(ENV))
        self.builds.append({"build_dir": build_dir, "sdkconfig": sdkconfig})
        return 0

    def flash_kernel(self, build_dir, port, baud, reset, sdkconfig=None):
        self.env_seen.append(os.environ.get(ENV))
        self.flashes.append({"build_dir": build_dir, "sdkconfig": sdkconfig})
        return 0


@pytest.fixture
def harness(monkeypatch, tmp_path):
    plugin = _Plugin()
    enforced = []
    state = SimpleNamespace(plugin=plugin, enforced=enforced, root=tmp_path,
                            psram_mb=8)
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(kernel, "_IDF_FILE", tmp_path / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "lilygo-t-embed-cc1101")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig",
                        lambda *a, **kw: enforced.append((a, kw)))
    monkeypatch.setattr(
        kernel, "get_board_plugin",
        lambda: (plugin, "xtensa", "esp32s3",
                 {"board": {"psram_size_mb": state.psram_mb}}))
    monkeypatch.setattr(
        kernel, "_resolve_flash_port",
        lambda args, console: SimpleNamespace(
            device="/dev/ttyACM9", notes=[], reset_args=lambda: []))
    monkeypatch.delenv(ENV, raising=False)
    return state


def test_psram_exec_build_uses_its_own_dir_sdkconfig_and_env(harness):
    cli.main(["flash", "kernel", "--psram-exec", "--build-only"])
    (build,) = harness.plugin.builds
    assert build["build_dir"] == harness.root / "build-psram-exec"
    assert build["sdkconfig"] == harness.root / "build-psram-exec" / "sdkconfig"
    assert harness.plugin.env_seen == ["1"]
    assert harness.plugin.flashes == []
    (args, kwargs), = harness.enforced
    assert args[1] == build["sdkconfig"]
    assert kwargs["extra_sources"] == [harness.root / "sdkconfig.psram-exec"]
    assert ENV not in os.environ


def test_psram_exec_flash_only_flashes_from_the_same_dir(harness):
    cli.main(["flash", "kernel", "--psram-exec", "--flash-only"])
    assert harness.plugin.builds == []
    (flash,) = harness.plugin.flashes
    assert flash["build_dir"] == harness.root / "build-psram-exec"
    assert flash["sdkconfig"] == harness.root / "build-psram-exec" / "sdkconfig"
    assert harness.plugin.env_seen == ["1"]
    assert len(harness.enforced) == 1


def test_default_build_keeps_build_dir_and_clears_a_stray_env_var(harness, monkeypatch):
    monkeypatch.setenv(ENV, "1")
    cli.main(["flash", "kernel", "--build-only"])
    (build,) = harness.plugin.builds
    assert build["build_dir"] == harness.root / "build"
    assert build["sdkconfig"] is None
    assert harness.plugin.env_seen == [None]
    assert os.environ[ENV] == "1"
    (args, kwargs), = harness.enforced
    assert args[1] == harness.root / "sdkconfig"
    assert "extra_sources" not in kwargs


def test_psram_exec_refused_before_any_build_on_a_board_without_psram(harness):
    harness.psram_mb = 0
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", "--psram-exec", "--build-only"])
    assert "PSRAM" in str(exc.value)
    assert harness.plugin.builds == [] and harness.plugin.flashes == []
    assert harness.enforced == []


def test_default_build_refuses_a_root_sdkconfig_with_the_symbol_on(harness):
    (harness.root / "sdkconfig").write_text(
        "CONFIG_SPIRAM=y\nCONFIG_DUNEOS_PSRAM_APP_EXEC=y\n")
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", "--build-only"])
    assert "--psram-exec" in str(exc.value)
    assert harness.plugin.builds == []


def test_default_build_accepts_a_root_sdkconfig_with_the_symbol_off(harness):
    (harness.root / "sdkconfig").write_text(
        "CONFIG_SPIRAM=y\n# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set\n")
    cli.main(["flash", "kernel", "--build-only"])
    assert len(harness.plugin.builds) == 1


def test_idf_plugin_points_idf_py_at_the_experiment_build(monkeypatch, tmp_path):
    seen = []
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_run_idf", lambda root, args: seen.append(args) or 0)
    build = tmp_path / "build-psram-exec"
    cfg = build / "sdkconfig"
    ESP_IDF.flash_kernel(build, "/dev/ttyACM9", 460800, [], sdkconfig=cfg)
    ESP_IDF.flash_kernel(build, "/dev/ttyACM9", 460800, [])
    assert seen == [["-B", str(build), "-D", f"SDKCONFIG={cfg}",
                     "-p", "/dev/ttyACM9", "flash"],
                    ["-p", "/dev/ttyACM9", "flash"]]


def test_enforcement_sees_the_overlay_against_a_stale_experiment_sdkconfig(
        monkeypatch, tmp_path):
    monkeypatch.setattr(sdkconfig_check, "DUNEOS_ROOT", tmp_path)
    (tmp_path / "sdkconfig.defaults").write_text("")
    (tmp_path / "boards" / "b").mkdir(parents=True)
    (tmp_path / "boards" / "b" / "sdkconfig.board").write_text("CONFIG_SPIRAM=y\n")
    overlay = tmp_path / "sdkconfig.psram-exec"
    overlay.write_text("CONFIG_DUNEOS_PSRAM_APP_EXEC=y\n")
    stale = tmp_path / "sdkconfig"
    stale.write_text("CONFIG_SPIRAM=y\n# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set\n")
    assert sdkconfig_check.check_build_sdkconfig("b", stale) == []
    assert sdkconfig_check.check_build_sdkconfig("b", stale, [overlay]) == [
        ("CONFIG_DUNEOS_PSRAM_APP_EXEC", "y", "n")]
