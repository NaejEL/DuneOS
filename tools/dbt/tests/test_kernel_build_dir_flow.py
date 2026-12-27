"""DBT-BUILDDIR-01 — every kernel consumer follows the per-board directory.

A fake root under tmp_path stands in for the repository and a recording runner
for idf.py; no ESP-IDF is started. A populated legacy `build/` sits in the fake
root of the reader tests: none of them may touch it.
"""

import argparse
import ast
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import (cli, constants, flashimg, kernel, qemu, release,  # noqa: E402
                 sdkconfig_check, system, testing, tui)
from dbt.builddir import kernel_build_dir, kernel_sdkconfig  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402
from dbt.toolchain import _esp_idf_env as ESP_IDF_ENV  # noqa: E402

A, B = "m5stack-cardputer", "lilygo-t-embed-cc1101"
SYMBOL = "CONFIG_ESP_MAIN_TASK_STACK_SIZE"


@pytest.fixture
def root(tmp_path, monkeypatch):
    for mod in (constants, kernel, sdkconfig_check, system, flashimg, release,
                qemu, tui, testing):
        monkeypatch.setattr(mod, "DUNEOS_ROOT", tmp_path)
    (tmp_path / "sdkconfig.defaults").write_text("CONFIG_X=y\n", encoding="utf-8")
    for board in (A, B):
        (tmp_path / "boards" / board).mkdir(parents=True)
        (tmp_path / "boards" / board / "sdkconfig.board").write_text(
            f"{SYMBOL}=4608\n", encoding="utf-8")
    return tmp_path


@pytest.fixture
def idf(root, monkeypatch):
    """Recording stand-in for idf.py; returns the argv list of each run."""
    calls: list = []
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", root / ".duneos_idf")
    monkeypatch.setattr(kernel, "ensure_board",
                        lambda c: (root / ".duneos_board").read_text().strip())
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "get_board_plugin",
                        lambda: (ESP_IDF, "xtensa", "esp32s3", {}))
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: root)
    monkeypatch.setattr(ESP_IDF, "_run_idf",
                        lambda idf_root, args, **kw: calls.append(args) or 0)
    return calls


def _use(root: Path, board: str) -> None:
    (root / ".duneos_board").write_text(board + "\n")


def _target(root: Path, board: str) -> list:
    build = root / f"build-{board}"
    return ["-B", str(build), "-D", f"SDKCONFIG={build / 'sdkconfig'}"]


def test_switching_boards_builds_in_each_boards_own_directory(root, idf):
    for board in (A, B, A):
        _use(root, board)
        cli.main(["flash", "kernel", "--build-only"])
    assert idf == [_target(root, b) + ["build"] for b in (A, B, A)]
    assert not (root / "sdkconfig").exists()


def _seed_stale(root: Path, board: str) -> Path:
    path = kernel_sdkconfig(board)
    path.parent.mkdir(parents=True)
    path.write_text(f"{SYMBOL}=3584\n", encoding="utf-8")
    return path


@pytest.mark.parametrize("flag", ["--build-only", "--flash-only"])
def test_a_stale_sdkconfig_refuses_only_its_own_board(root, idf, capsys, flag):
    stale = _seed_stale(root, A)
    kernel_sdkconfig(B).parent.mkdir(parents=True)
    kernel_sdkconfig(B).write_text(f"{SYMBOL}=4608\n", encoding="utf-8")

    _use(root, A)
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", flag])
    assert exc.value.code == 1
    out = capsys.readouterr().out
    assert str(stale) in out
    assert "idf.py fullclean" not in out
    assert idf == []

    _use(root, B)
    cli.main(["flash", "kernel", "--build-only"])
    assert idf == [_target(root, B) + ["build"]]


def test_flash_and_monitor_carry_the_same_target_as_the_build(root, monkeypatch):
    calls: list = []
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: root)
    monkeypatch.setattr(ESP_IDF, "_run_idf", lambda r, args, **kw: calls.append(args) or 0)
    build, sdk = kernel_build_dir(A), kernel_sdkconfig(A)

    ESP_IDF.build_kernel(root / "boards" / A, build, None, sdkconfig=sdk)
    ESP_IDF.flash_kernel(build, "/dev/ttyACM0", 460800, [], sdkconfig=sdk)
    ESP_IDF.monitor("/dev/ttyACM0", build, sdk)

    prefix = _target(root, A)
    assert calls == [prefix + ["build"], prefix + ["-p", "/dev/ttyACM0", "flash", "--all"],
                     prefix + ["-p", "/dev/ttyACM0", "monitor"]]


def test_esptool_flashes_from_the_board_directory(root, monkeypatch):
    build = kernel_build_dir(A)
    build.mkdir()
    (build / "flash_args").write_text("0x0 bootloader.bin\n")
    ran: list = []
    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF.subprocess, "run",
                        lambda cmd, **kw: ran.append(kw) or argparse.Namespace(returncode=0))
    monkeypatch.setattr(ESP_IDF, "_active_idf_target", lambda: "esp32s3")
    assert ESP_IDF.flash_kernel(build, "/dev/ttyACM0", 460800,
                                ["--after", "no-reset"]) == 0
    assert ran[0]["cwd"] == build


def test_flash_only_without_a_build_names_the_directory(root, monkeypatch):
    build = kernel_build_dir(A)
    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    with pytest.raises(SystemExit) as exc:
        ESP_IDF.flash_kernel(build, "/dev/ttyACM0", 460800, ["--after", "no-reset"])
    assert str(build) in str(exc.value)
    assert "dbt flash kernel --build-only" in str(exc.value)


def _built_image(board: str, built_for: str | None) -> Path:
    build = kernel_build_dir(board)
    (build / "bootloader").mkdir(parents=True)
    (build / "bootloader" / "bootloader.bin").write_bytes(b"b")
    (build / "duneos.bin").write_bytes(b"kernel")
    (build / "flash_args").write_text("--flash-mode dio\n0x1000 bootloader/bootloader.bin\n0x10000 duneos.bin\n")
    (build / "flasher_args.json").write_text(
        '{"extra_esptool_args": {"after": "hard-reset", "before": "default-reset", "chip": "esp32"}}')
    if built_for:
        (build / ESP_IDF.BOARD_STAMP).write_text(built_for)
    return build


@pytest.fixture
def esptool(root, idf, monkeypatch):
    """The esptool commands run; the port asks for the resets in `reset`."""
    ran, reset = [], []
    port = argparse.Namespace(device="/dev/ttyACM0", notes=[], reset_args=lambda: list(reset))
    monkeypatch.setattr(kernel, "_resolve_flash_port", lambda args, console: port)
    monkeypatch.setattr(ESP_IDF, "_find_esptool", lambda: "esptool")
    monkeypatch.setattr(ESP_IDF.subprocess, "run",
                        lambda cmd, **kw: ran.append((cmd, kw)) or argparse.Namespace(returncode=0))
    return argparse.Namespace(ran=ran, reset=reset)


@pytest.mark.parametrize("reset", [[], ["--after", "watchdog-reset"]])
def test_flash_only_writes_the_image_as_built_and_never_starts_idf(root, idf, esptool, capsys, reset):
    _use(root, A)
    build = _built_image(A, A)
    esptool.reset += reset
    cli.main(["flash", "kernel", "--flash-only"])
    assert idf == []
    (cmd, kw), = esptool.ran
    assert cmd == ["esptool", "--chip", "esp32", "--port", "/dev/ttyACM0", "--baud", "460800",
                   *(reset or ["--before", "default-reset", "--after", "hard-reset"]), "write_flash", "@flash_args"]
    assert kw["cwd"] == build
    assert "Image: no version, 6 bytes, built 20" in capsys.readouterr().out


@pytest.mark.parametrize("lost", ["flash_args", "duneos.bin", "bootloader/bootloader.bin"])
def test_flash_only_refuses_when_there_is_no_built_image(root, idf, esptool, lost):
    _use(root, A)
    (_built_image(A, A) / lost).unlink()
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", "--flash-only"])
    assert "no built kernel in" in str(exc.value) and lost in str(exc.value)
    assert esptool.ran == [] and idf == []


@pytest.mark.parametrize("built_for, said", [(B, f"built for {B}"), (None, "a board it does not name")])
def test_flash_only_refuses_an_image_built_for_another_board(root, idf, esptool, built_for, said):
    _use(root, A)
    _built_image(A, built_for)
    with pytest.raises(SystemExit) as exc:
        cli.main(["flash", "kernel", "--flash-only"])
    assert said in str(exc.value) and f"not for {A}" in str(exc.value)
    assert esptool.ran == [] and idf == []


def test_the_board_stamp_is_the_file_cmake_writes():
    import subprocess
    cmake = subprocess.run(["git", "-C", str(REPO_ROOT), "show", ":CMakeLists.txt"], capture_output=True,
                           text=True, check=True).stdout
    assert f"/{ESP_IDF.BOARD_STAMP}\")" in cmake


def test_the_legacy_layout_is_announced_once_and_left_alone(root, idf, capsys):
    legacy = {root / "sdkconfig": b"CONFIG_OLD=y\n",
              root / "sdkconfig.old": b"CONFIG_OLDER=y\n",
              root / "build" / "CMakeCache.txt": b"cache\n"}
    (root / "build").mkdir()
    for path, data in legacy.items():
        path.write_bytes(data)
    _use(root, A)
    cli.main(["flash", "kernel", "--build-only"])
    lines = [ln for ln in capsys.readouterr().out.splitlines() if "unused" in ln]
    assert len(lines) == 1
    assert "sdkconfig" in lines[0] and "build" in lines[0]
    assert "rm -rf build sdkconfig sdkconfig.old" in lines[0]
    assert {p: p.read_bytes() for p in legacy} == legacy


def test_no_notice_without_the_legacy_layout(root, idf, capsys):
    _use(root, A)
    cli.main(["flash", "kernel", "--build-only"])
    assert "unused" not in capsys.readouterr().out


# --- readers ---------------------------------------------------------------

@pytest.fixture
def legacy_build(root):
    legacy = root / "build"
    legacy.mkdir()
    (legacy / "duneos.bin").write_bytes(b"L" * 777)
    return legacy


def _built(board: str, size: int) -> Path:
    build = kernel_build_dir(board)
    build.mkdir(parents=True, exist_ok=True)
    (build / "duneos.bin").write_bytes(b"K" * size)
    return build


def test_kernel_image_size_reads_the_boards_directory(root, legacy_build, monkeypatch):
    _built(A, 1234)
    assert system.kernel_image_size(A) == 1234
    assert system.kernel_image_size(B) == 0
    monkeypatch.setattr(system, "parse_partition_sizes", lambda b: {})
    assert system.compute_image_sizes({"board": A, "name": "p"})["kernel_size"] == 1234


def test_local_kernel_version_reads_the_boards_directory(root, legacy_build):
    desc = bytearray(0x60)
    desc[0x20:0x24] = b"\x32\x54\xcd\xab"
    desc[0x30:0x37] = b"e6a2aa2"
    (_built(A, 0) / "duneos.bin").write_bytes(bytes(desc))
    assert flashimg._local_kernel_version(A) == "e6a2aa2"
    assert flashimg._local_kernel_version(B) is None


def test_flashimg_writes_into_the_boards_directory(root, legacy_build, monkeypatch):
    monkeypatch.setattr(flashimg, "_stage", lambda *a, **kw: 0)
    monkeypatch.setattr(flashimg, "_get_sysbin_size", lambda b: 1 << 20)
    monkeypatch.setattr(flashimg, "_create_image",
                        lambda staging, out, *a: (out.parent.mkdir(parents=True, exist_ok=True),
                                              out.write_bytes(b"\0")))
    args = argparse.Namespace(board=A, profile={"name": "p", "board": A},
                              build=False, image_only=True, no_init=False)
    flashimg.cmd_flashimg(args)
    assert (kernel_build_dir(A) / "sysbin.bin").exists()
    assert not (legacy_build / "sysbin.bin").exists()
    assert not (legacy_build / "sysbin_staging").exists()


def test_release_firmware_comes_from_the_boards_directory(root, legacy_build,
                                                          monkeypatch):
    monkeypatch.setattr(kernel, "cmd_flash_kernel", lambda args: None)
    monkeypatch.setattr(qemu, "_read_board_file", lambda: B)
    steps = release.make_steps()
    assert steps.build_firmware() == kernel_build_dir(B)


def _run_qemu(root, monkeypatch, argv) -> list:
    seen: list = []

    class Plugin:
        @staticmethod
        def build_kernel(*a, **kw):
            return 0

        @staticmethod
        def run_qemu(*a, **kw):
            return ("ok", 0)

    board = "esp32s3-qemu"
    (root / "boards" / board).mkdir(parents=True)
    (root / "boards" / board / "board.yaml").write_text("board: {}\n")
    _use(root, board)
    from dbt import setup, toolchain
    monkeypatch.setattr(setup, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(toolchain, "get_board_plugin",
                        lambda: (Plugin, "xtensa", "esp32s3", {}))
    monkeypatch.setattr(qemu, "_run_payload",
                        lambda payload, plugin, board, build_dir, *a, **kw:
                        seen.append(build_dir) or (0, ""))
    with pytest.raises(SystemExit) as exc:
        cli.main(["qemu", "--no-build", *argv])
    assert exc.value.code == 0
    return seen


def test_qemu_defaults_to_the_boards_directory(root, monkeypatch):
    seen = _run_qemu(root, monkeypatch, [])
    assert set(seen) == {kernel_build_dir("esp32s3-qemu")}


def test_qemu_explicit_build_dir_wins(root, monkeypatch):
    seen = _run_qemu(root, monkeypatch, ["--build-dir", str(root / "elsewhere")])
    assert set(seen) == {root / "elsewhere"}


def test_the_test_gate_boots_qemu_from_the_boards_directory(root, monkeypatch):
    argv: list = []
    monkeypatch.setattr(testing, "_active_board", lambda: "esp32s3-qemu")
    monkeypatch.setattr(testing, "_run", lambda cmd, **kw: argv.extend(cmd) or 0)
    testing._run_qemu()
    assert argv[argv.index("--build-dir") + 1] == str(kernel_build_dir("esp32s3-qemu"))


@pytest.mark.parametrize("method", ["_worker_flash_kernel", "_run_monitor"])
def test_the_tui_uses_the_boards_directory_for_build_flash_and_monitor(method):
    tree = ast.parse((REPO_ROOT / "tools" / "dbt" / "tui.py").read_text(encoding="utf-8"))
    node = next(n for n in ast.walk(tree)
                if isinstance(n, ast.FunctionDef) and n.name == method)
    called = [c.func.id for c in ast.walk(node)
              if isinstance(c, ast.Call) and isinstance(c.func, ast.Name)]
    assert "kernel_build_dir" in called
    assert "kernel_sdkconfig" in called


def test_the_tui_guard_reads_the_boards_sdkconfig(root):
    seeded = _seed_stale(root, A)
    errors: list = []

    class App:
        def call_from_thread(self, fn, *args):
            return fn(*args)

        def _log_ansi(self, line):
            pass

        def _err(self, title, body):
            errors.append(body)

    assert tui.DbtApp._check_sdkconfig(App(), A) is False
    assert str(seeded) in errors[0]
    assert tui.DbtApp._check_sdkconfig(App(), B) is True


def test_a_directory_of_another_esp_idf_gets_the_one_message_that_says_so(root, idf, capsys):
    """Its sdkconfig contradicts the board too; the list of symbols would hide the cause."""
    _use(root, A)
    path = _seed_stale(root, A)
    path.write_text("# Espressif IoT Development Framework (ESP-IDF) 6.0.1 Project Configuration\n"
                    + path.read_text())
    with pytest.raises(SystemExit) as stop:
        cli.main(["flash", "kernel", "--build-only"])
    assert "ESP-IDF 6.0" in str(stop.value)
    assert SYMBOL not in capsys.readouterr().out
    assert idf == []
