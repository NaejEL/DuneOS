"""SPEC-dbt-build-01 — a capability skip is reported as a skip, never as
"Build OK" and never as a failure.

Entered through dbt.cli.main() or the module functions: tools/dbt.py
bootstraps a venv from PyPI (recorded lesson). No cross-compiler is needed —
get_board_plugin and find_compiler are stubbed — and every app dir and board
YAML is built under tmp_path (LEG-38).
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builder, capabilities, cli, constants, qemu, system  # noqa: E402
from dbt.builder import BUILT, BuildResult  # noqa: E402
from dbt.toolchain import get_board_plugin  # noqa: E402


class FakePlugin:
    @staticmethod
    def find_compiler(arch, cpu):
        return {"cc": "no-such-cc", "ld": "no-such-ld", "objcopy": "",
                "readelf": "", "nm": ""}

    @staticmethod
    def cflags(board_cfg, tc=None):
        return []


def make_app(root: Path, name: str, capabilities_=(), valid=True) -> Path:
    app = root / "apps" / "user" / name
    app.mkdir(parents=True)
    lines = [f"name: {name}", 'version: "0.1.0"']
    if valid:
        lines.append("required_abi_version: 1")
    if capabilities_:
        lines.append(f"capabilities: [{', '.join(capabilities_)}]")
    (app / "duneos.yaml").write_text("\n".join(lines) + "\n")
    (app / f"{name}.c").write_text("void app_main(void) {}\n")
    return app


def stub_board(monkeypatch, board_cfg: dict) -> None:
    cfg = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}, **board_cfg}

    def fake_get_board_plugin():
        return FakePlugin, "xtensa-esp32s3", "esp32s3", cfg
    monkeypatch.setattr(cli, "get_board_plugin", fake_get_board_plugin)
    # deploy_single's requires warning (ADR 045) falls back to .duneos_board,
    # which is gitignored (LEG-38); the stubbed board is the only board here.
    from dbt import requires
    monkeypatch.setattr(requires, "active_board", lambda root: None)


def run_cli(monkeypatch, argv) -> int:
    monkeypatch.setattr(sys, "argv", ["dbt", *argv])
    try:
        cli.main(argv)
    except SystemExit as e:
        code = e.code
        return code if isinstance(code, int) else (0 if code is None else 1)
    return 0


def stub_good_build(monkeypatch, good: str) -> None:
    """The app named `good` builds (an ELF appears); the rest go through the
    real build_single, which reaches the skip or the failure before any
    compiler call."""
    real = builder.build_single

    def fake(app_dir, *rest):
        if app_dir.name == good:
            out = app_dir / constants.APP_BUILD_DIR
            out.mkdir(exist_ok=True)
            (out / constants.APP_ELF_NAME).write_bytes(b"\x7fELF")
            return BUILT
        return real(app_dir, *rest)
    monkeypatch.setattr(cli, "build_single", fake)
    monkeypatch.setattr(builder, "build_single", fake)


def use_apps(monkeypatch, root: Path, apps) -> None:
    monkeypatch.setattr(cli, "DUNEOS_ROOT", root)
    monkeypatch.setattr(cli, "find_apps", lambda: [(a, False) for a in apps])


# --- dbt build ------------------------------------------------------------


def test_build_skipped_app_reports_skipped_and_exits_nonzero(
        tmp_path, monkeypatch, capsys):
    app = make_app(tmp_path, "needs_display", ["display"])
    stub_board(monkeypatch, {})
    monkeypatch.chdir(app)

    code = run_cli(monkeypatch, ["build"])

    out, err = capsys.readouterr()
    skipped = [line for line in (out + err).splitlines() if "SKIPPED" in line]
    assert skipped and any("display" in line for line in skipped)
    assert "Build OK" not in out + err
    assert not (app / "build" / "app.elf").exists()
    assert code != 0
    assert code == cli.EXIT_SKIPPED != 1


def test_build_kernel_served_skip_is_not_build_ok(tmp_path, monkeypatch, capsys):
    monkeypatch.setitem(capabilities.CAPABILITY_MAP, "display",
                        {"board_key": ["display", "driver"],
                         "sources": ["{sdk}/display/lib{driver}.c"],
                         "kernel_served": {"builtin"}})
    app = make_app(tmp_path, "needs_display", ["display"])
    stub_board(monkeypatch, {"display": {"driver": "builtin"}})
    monkeypatch.chdir(app)

    code = run_cli(monkeypatch, ["build"])

    out, err = capsys.readouterr()
    assert "SKIPPED" in out + err
    assert "kernel-served" in out + err
    assert "Build OK" not in out + err
    assert code != 0


def test_build_success_still_reports_build_ok(tmp_path, monkeypatch, capsys):
    app = make_app(tmp_path, "plain")
    stub_board(monkeypatch, {})
    stub_good_build(monkeypatch, "plain")
    monkeypatch.chdir(app)

    code = run_cli(monkeypatch, ["build"])

    out, _ = capsys.readouterr()
    assert code == 0
    assert "Build OK →" in out
    assert str(app / "build" / "app.elf") in out


def test_skip_names_the_board_when_one_is_known(tmp_path, monkeypatch, capsys):
    app = make_app(tmp_path, "needs_display", ["display"])
    stub_board(monkeypatch, {"board": {"name": "tiny-board"}})
    monkeypatch.chdir(app)

    run_cli(monkeypatch, ["build"])

    out, _ = capsys.readouterr()
    assert "tiny-board" in out


def test_a_build_result_cannot_be_truth_tested():
    with pytest.raises(TypeError):
        bool(BUILT)


# --- dbt buildall / flash sd ------------------------------------------------


def three_apps(tmp_path):
    return (make_app(tmp_path, "good"),
            make_app(tmp_path, "needs_display", ["display"]),
            make_app(tmp_path, "broken", valid=False))


def test_buildall_counts_skips_separately(tmp_path, monkeypatch, capsys):
    good, skipped, broken = three_apps(tmp_path)
    stub_board(monkeypatch, {})
    stub_good_build(monkeypatch, "good")
    use_apps(monkeypatch, tmp_path, [good, skipped, broken])

    code = run_cli(monkeypatch, ["buildall"])

    out, _ = capsys.readouterr()
    summary = [line for line in out.splitlines() if "Results:" in line]
    assert summary == ["  Results: 1/3 OK  1 SKIPPED  1 FAILED"]
    failed_block = out.split("Failed apps:")[1]
    assert "needs_display" not in failed_block
    assert "broken" in failed_block
    skipped_block = out.split("Skipped apps")[1].split("Failed apps:")[0]
    assert "needs_display" in skipped_block and "display" in skipped_block
    assert code == 1


def test_buildall_only_skips_exits_zero(tmp_path, monkeypatch, capsys):
    good, skipped, _ = three_apps(tmp_path)
    stub_board(monkeypatch, {})
    stub_good_build(monkeypatch, "good")
    use_apps(monkeypatch, tmp_path, [good, skipped])

    code = run_cli(monkeypatch, ["buildall"])

    out, _ = capsys.readouterr()
    assert code == 0
    assert "Results: 1/2 OK  1 SKIPPED" in out
    assert "FAILED" not in out


def test_buildall_deploy_does_not_deploy_or_fail_skipped_app(
        tmp_path, monkeypatch, capsys):
    good, skipped, _ = three_apps(tmp_path)
    stub_board(monkeypatch, {})
    stub_good_build(monkeypatch, "good")
    use_apps(monkeypatch, tmp_path, [good, skipped])
    sd = tmp_path / "sd"
    sd.mkdir()

    code = run_cli(monkeypatch, ["buildall", str(sd)])

    out, err = capsys.readouterr()
    assert code == 0
    assert "app.elf not found" not in out + err
    assert "FAILED" not in out
    assert (sd / "apps" / "good.dap").exists()
    assert not [p for p in sd.rglob("*") if "needs_display" in p.name]


def test_flash_sd_skipped_app_is_not_a_failure(tmp_path, monkeypatch, capsys):
    good, skipped, _ = three_apps(tmp_path)
    stub_board(monkeypatch, {})
    stub_good_build(monkeypatch, "good")
    use_apps(monkeypatch, tmp_path, [good, skipped])
    sd = tmp_path / "sd"
    sd.mkdir()

    code = run_cli(monkeypatch, ["flash", "sd", str(sd)])

    out, err = capsys.readouterr()
    assert code == 0
    assert "app.elf not found" not in out + err
    assert "1/2 deployed" in out and "1 SKIPPED" in out
    assert "FAILED" not in out
    assert not [p for p in sd.rglob("*") if "needs_display" in p.name]


# --- dbt system build ---------------------------------------------------------


def test_build_profile_skip_keeps_exit_zero(tmp_path, monkeypatch, capsys):
    good = make_app(tmp_path, "good")
    skipped = make_app(tmp_path, "needs_display", ["display"])
    stub_good_build(monkeypatch, "good")
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "_app_map",
                        lambda: {"good": good, "needs_display": skipped})
    board_cfg = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}}
    profile = {"apps_flash": ["good"], "apps_sd": ["needs_display"]}

    rc = system.build_profile(profile, FakePlugin, "xtensa-esp32s3", "esp32s3",
                              board_cfg, FakePlugin.find_compiler("", ""))

    out, _ = capsys.readouterr()
    assert rc == 0
    assert "Build: 1/2 OK  1 SKIPPED" in out
    assert "FAILED" not in out


def test_ci_apps_build_command_is_unchanged():
    ci = (REPO_ROOT / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
    assert "python tools/dbt.py system build --profile" in ci


# --- dbt qemu -------------------------------------------------------------------


def test_qemu_skipped_payload_is_a_build_error(tmp_path, monkeypatch):
    make_app(tmp_path, "needs_display", ["display"])
    monkeypatch.setattr(qemu, "DUNEOS_ROOT", tmp_path)
    payload = qemu.PAYLOADS[0]._replace(app="needs_display")
    board_cfg = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}}

    with pytest.raises(SystemExit) as exc:
        qemu._build_payloads((payload,), FakePlugin, "xtensa-esp32s3",
                             "esp32s3", board_cfg)
    assert exc.value.code == qemu.EXIT_BUILD


def test_qemu_failed_payload_is_still_a_build_error(tmp_path, monkeypatch):
    make_app(tmp_path, "broken", valid=False)
    monkeypatch.setattr(qemu, "DUNEOS_ROOT", tmp_path)
    payload = qemu.PAYLOADS[0]._replace(app="broken")
    board_cfg = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}}

    with pytest.raises(SystemExit) as exc:
        qemu._build_payloads((payload,), FakePlugin, "xtensa-esp32s3",
                             "esp32s3", board_cfg)
    assert exc.value.code == qemu.EXIT_BUILD


# --- the board fallback ---------------------------------------------------------


def test_missing_board_file_warns(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)

    _plugin, arch, cpu, board_cfg = get_board_plugin()

    out, err = capsys.readouterr()
    assert ".duneos_board" in err
    assert "no board capabilities are available" in err
    assert out == ""
    assert (arch, cpu) == ("xtensa-esp32s3", "esp32s3")
    assert board_cfg == {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3"}}


def test_unknown_board_name_warns(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    (tmp_path / ".duneos_board").write_text("ghost-board\n")

    _plugin, arch, cpu, _cfg = get_board_plugin()

    _out, err = capsys.readouterr()
    assert "ghost-board" in err
    assert "no board capabilities are available" in err
    assert (arch, cpu) == ("xtensa-esp32s3", "esp32s3")


def test_known_board_does_not_warn(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(constants, "DUNEOS_ROOT", tmp_path)
    (tmp_path / ".duneos_board").write_text("real-board\n")
    board_dir = tmp_path / "boards" / "real-board"
    board_dir.mkdir(parents=True)
    (board_dir / "board.yaml").write_text(
        "board:\n  name: real-board\n  cpu: esp32s3\n"
        "display:\n  driver: st7789\n")

    _plugin, _arch, _cpu, board_cfg = get_board_plugin()

    _out, err = capsys.readouterr()
    assert err == ""
    assert board_cfg["display"]["driver"] == "st7789"


def test_the_result_type_tells_the_three_outcomes_apart():
    skip = BuildResult(builder.BuildStatus.SKIPPED, "why")
    assert (BUILT.built, skip.skipped, builder.FAILED.failed) == (True, True, True)
    assert not (skip.built or skip.failed)
