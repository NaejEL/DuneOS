"""PSRAM-EXEC-01 — `dbt flash kernel --no-psram-exec` (AC4, AC5).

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

from dbt import cli, constants, kernel, sdkconfig_check  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402
from dbt.toolchain import _esp_idf_env as ESP_IDF_ENV  # noqa: E402

ENV = "DUNEOS_NO_PSRAM_EXEC"


class _Plugin:
    TOOLCHAIN_MARKER = ".duneos_idf"

    def __init__(self):
        self.builds = []
        self.flashes = []
        self.env_seen = []

    def find_toolchain_root(self):
        return Path("/idf")

    def write_toolchain_path_marker(self, root):
        pass

    def build_kernel(self, board_dir, build_dir, port, sdkconfig=None):
        self.env_seen.append(os.environ.get(ENV))
        self.builds.append({"build_dir": build_dir, "sdkconfig": sdkconfig})
        return 0

    def flash_kernel(self, build_dir, port, baud, reset, sdkconfig=None):
        self.env_seen.append(os.environ.get(ENV))
        self.flashes.append({"build_dir": build_dir, "sdkconfig": sdkconfig})
        return 0

    def image_kernel_version(self, image):
        return "v0"

    built_image_problem = staticmethod(ESP_IDF.built_image_problem)
    built_image_resets = staticmethod(ESP_IDF.built_image_resets)


@pytest.fixture
def harness(monkeypatch, tmp_path):
    plugin = _Plugin()
    enforced = []
    state = SimpleNamespace(plugin=plugin, enforced=enforced, root=tmp_path,
                            opted_in=True)
    monkeypatch.setattr(kernel, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", tmp_path / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "lilygo-t-embed-cc1101")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig",
                        lambda *a, **kw: enforced.append((a, kw)))
    monkeypatch.setattr(
        kernel, "get_board_plugin",
        lambda: (plugin, "xtensa", "esp32s3",
                 {"board": {"psram_size_mb": 8,
                            "psram_app_exec": state.opted_in or None}}))
    monkeypatch.setattr(
        kernel, "_resolve_flash_port",
        lambda args, console: SimpleNamespace(
            device="/dev/ttyACM9", notes=[], reset_args=lambda: []))
    monkeypatch.delenv(ENV, raising=False)
    return state


def _dirs(root, board="lilygo-t-embed-cc1101", variant=None):
    name = f"build-{board}" + (f".{variant}" if variant else "")
    return root / name, root / name / "sdkconfig"


def test_default_build_uses_the_boards_own_dir_and_no_overlay(harness):
    cli.main(["flash", "kernel", "--build-only"])
    (build,) = harness.plugin.builds
    build_dir, cfg = _dirs(harness.root)
    assert build["build_dir"] == build_dir and build["sdkconfig"] == cfg
    assert harness.plugin.env_seen == [None]
    (args, kwargs), = harness.enforced
    assert args[1] == cfg
    assert "extra_sources" not in kwargs


def test_no_psram_exec_build_uses_its_own_dir_sdkconfig_overlay_and_env(harness):
    cli.main(["flash", "kernel", "--no-psram-exec", "--build-only"])
    (build,) = harness.plugin.builds
    build_dir, cfg = _dirs(harness.root, variant="no-psram-exec")
    assert build["build_dir"] == build_dir and build["sdkconfig"] == cfg
    assert harness.plugin.env_seen == ["1"]
    assert harness.plugin.flashes == []
    (args, kwargs), = harness.enforced
    assert args[1] == cfg
    assert kwargs["extra_sources"] == [harness.root / "kconfig" / "sdkconfig.no-psram-exec"]
    assert ENV not in os.environ


def test_no_psram_exec_flash_only_flashes_from_the_same_dir(harness):
    built, _ = _dirs(harness.root, variant="no-psram-exec")
    built.mkdir(parents=True)
    (built / "duneos.bin").write_bytes(b"kernel")
    (built / "flash_args").write_text("0x10000 duneos.bin\n")
    (built / ESP_IDF.BOARD_STAMP).write_text("lilygo-t-embed-cc1101")
    cli.main(["flash", "kernel", "--no-psram-exec", "--flash-only"])
    assert harness.plugin.builds == []
    (flash,) = harness.plugin.flashes
    build_dir, cfg = _dirs(harness.root, variant="no-psram-exec")
    assert flash["build_dir"] == build_dir and flash["sdkconfig"] == cfg
    assert harness.plugin.env_seen == ["1"]


def test_default_build_clears_a_stray_env_var_and_restores_it(harness, monkeypatch):
    monkeypatch.setenv(ENV, "1")
    cli.main(["flash", "kernel", "--build-only"])
    assert harness.plugin.env_seen == [None]
    assert os.environ[ENV] == "1"


def test_no_psram_exec_refused_on_a_board_that_does_not_opt_in(harness):
    harness.opted_in = False
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", "--no-psram-exec", "--build-only"])
    assert "psram_app_exec" in str(exc.value)
    assert harness.plugin.builds == [] and harness.plugin.flashes == []
    assert harness.enforced == []


def test_the_cardputer_build_dir_is_its_own_and_never_the_tembeds(harness, monkeypatch):
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "m5stack-cardputer")
    harness.opted_in = False
    cli.main(["flash", "kernel", "--build-only"])
    (build,) = harness.plugin.builds
    build_dir, _ = _dirs(harness.root, board="m5stack-cardputer")
    tembed_dir, _ = _dirs(harness.root)
    assert build["build_dir"] == build_dir != tembed_dir


def test_idf_plugin_points_idf_py_at_the_ab_build(monkeypatch, tmp_path):
    seen = []
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_run_idf", lambda root, args, **kw: seen.append(args) or 0)
    build = tmp_path / "build-b.no-psram-exec"
    cfg = build / "sdkconfig"
    ESP_IDF.flash_kernel(build, "/dev/ttyACM9", 460800, [], sdkconfig=cfg)
    assert seen == [["-B", str(build), "-D", f"SDKCONFIG={cfg}",
                     "-p", "/dev/ttyACM9", "flash", "--all"]]


def test_enforcement_sees_the_overlay_against_a_stale_default_sdkconfig(
        monkeypatch, tmp_path):
    monkeypatch.setattr(sdkconfig_check, "DUNEOS_ROOT", tmp_path)
    (tmp_path / "sdkconfig.defaults").write_text("")
    (tmp_path / "boards" / "b").mkdir(parents=True)
    (tmp_path / "boards" / "b" / "sdkconfig.board").write_text(
        "CONFIG_SPIRAM=y\nCONFIG_DUNEOS_PSRAM_APP_EXEC=y\n")
    (tmp_path / "kconfig").mkdir()
    overlay = tmp_path / "kconfig" / "sdkconfig.no-psram-exec"
    overlay.write_text("# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set\n")
    cached = tmp_path / "sdkconfig"
    cached.write_text("CONFIG_SPIRAM=y\n# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set\n")
    assert sdkconfig_check.check_build_sdkconfig("b", cached) == [
        ("CONFIG_DUNEOS_PSRAM_APP_EXEC", "y", "n")]
    assert sdkconfig_check.check_build_sdkconfig("b", cached, [overlay]) == []
