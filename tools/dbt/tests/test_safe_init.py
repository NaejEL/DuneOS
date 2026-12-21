"""SAFE-01 — /init.yaml.safe starts the console shell board.yaml implies.

Every board.yaml here is written into tmp_path; the three shells' manifests are
copied from the tracked apps/system/*/duneos.yaml, so the capability each one
declares is the one under test. Nothing gitignored is read (LEG-38): the one
check that needs sdkconfig.board gets it from the `regenerated_root` fixture.
"""

import shutil
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, flashimg, system  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources  # noqa: E402

BOARD = "tb-safe"
SHELLS = ("usb_shell", "jtag_shell", "uart_shell")

CDC_BOARD = ("board:\n  name: tb-safe\n  console: none\n"
             "  usb:\n    mode: otg\n    cdc:\n      enabled: true\n")
JTAG_BOARD = "board:\n  name: tb-safe\n  console: usb_jtag\n"
UART_BOARD = "board:\n  name: tb-safe\n  console: uart\n"
PIN = "  recovery_pin:\n    pin: 6\n    active_low: true\n"


def _root(monkeypatch, tmp_path: Path, board_yaml: str,
          built=SHELLS, extra_apps: dict[str, str] | None = None) -> Path:
    """A stand-in repo: one board, the three shells (built or not)."""
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", tmp_path)
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    board_dir = tmp_path / "boards" / BOARD
    board_dir.mkdir(parents=True)
    (board_dir / "board.yaml").write_text(board_yaml)

    entries = []
    for name in SHELLS:
        app_dir = tmp_path / "apps" / "system" / name
        app_dir.mkdir(parents=True)
        shutil.copyfile(REPO_ROOT / "apps" / "system" / name / "duneos.yaml",
                        app_dir / "duneos.yaml")
        entries.append((app_dir, False))
    for name, manifest in (extra_apps or {}).items():
        app_dir = tmp_path / "apps" / "user" / name
        app_dir.mkdir(parents=True)
        (app_dir / "duneos.yaml").write_text(manifest)
        entries.append((app_dir, False))
    for app_dir, _ in entries:
        if app_dir.name in built:
            (app_dir / "build").mkdir()
            (app_dir / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 60)
            board_record.write(app_dir / "build", BOARD)

    monkeypatch.setattr(flashimg, "find_apps", lambda: entries)
    monkeypatch.setattr(system, "_app_map",
                        lambda: {d.name: d for d, _ in entries})
    monkeypatch.setattr(system, "_read_sdkconfig", lambda board: [])
    return tmp_path


def _profile(apps=(), init=()) -> dict:
    return {"name": "tb-p", "board": BOARD, "apps_flash": list(apps),
            "init_flash": [{"path": f"/bin/{a}.dap", "restart": "always"}
                           for a in init],
            "apps_sd": [], "init_sd": []}


def _safe_paths(staging: Path) -> list[str]:
    return [line.split("path:", 1)[1].strip()
            for line in (staging / "init.yaml.safe").read_text().splitlines()
            if line.strip().startswith("- path:")]


def _assert_every_safe_path_is_staged(staging: Path) -> None:
    paths = _safe_paths(staging)
    assert paths
    for p in paths:
        assert (staging / p.lstrip("/")).is_file(), f"{p} missing from staging"


# --- AC1 -------------------------------------------------------------------

def test_flashimg_defines_no_shell_by_name():
    hits = [line for line in Path(flashimg.__file__).read_text().splitlines()
            if "usb_shell" in line and ("path:" in line or "services" in line)]
    assert not hits
    assert not hasattr(flashimg, "_SAFE_INIT_YAML")


# --- AC2 / AC4 -------------------------------------------------------------

@pytest.mark.parametrize("board_yaml,shell", [
    (CDC_BOARD, "usb_shell"),
    (JTAG_BOARD, "jtag_shell"),
    (UART_BOARD, "uart_shell"),
    (CDC_BOARD + PIN, "usb_shell"),
    (JTAG_BOARD + PIN, "jtag_shell"),
    (UART_BOARD + PIN, "uart_shell"),
])
def test_safe_init_is_derived_from_board_yaml(monkeypatch, tmp_path,
                                              board_yaml, shell):
    _root(monkeypatch, tmp_path, board_yaml)
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile([shell], [shell]))
    safe = (staging / "init.yaml.safe").read_text()
    assert f"path: /bin/{shell}.dap" in safe
    assert "restart: always" in safe
    assert _safe_paths(staging) == [f"/bin/{shell}.dap"]
    _assert_every_safe_path_is_staged(staging)


@pytest.mark.parametrize("board_yaml,shell", [
    (CDC_BOARD + PIN, "usb_shell"),
    (JTAG_BOARD + PIN, "jtag_shell"),
    (UART_BOARD, "uart_shell"),
])
def test_an_absent_safe_shell_is_added_to_bin(monkeypatch, tmp_path,
                                              board_yaml, shell):
    _root(monkeypatch, tmp_path, board_yaml)
    staging = tmp_path / "staging"
    n = flashimg._stage(staging, BOARD, _profile())
    # The "N app(s) staged" line must count the shell staging added.
    assert n == 1
    assert [p.name for p in (staging / "bin").iterdir()] == [f"{shell}.dap"]
    _assert_every_safe_path_is_staged(staging)


def test_an_unbuilt_safe_shell_is_refused_by_name(monkeypatch, tmp_path):
    _root(monkeypatch, tmp_path, JTAG_BOARD + PIN, built=("usb_shell",))
    with pytest.raises(SystemExit) as exc:
        flashimg._stage(tmp_path / "staging", BOARD, _profile())
    msg = str(exc.value)
    assert "jtag_shell" in msg and "init.yaml.safe" in msg
    assert not (tmp_path / "staging" / "init.yaml.safe").exists()


def test_no_init_stages_no_safe_shell(monkeypatch, tmp_path):
    # The QEMU autoboot bench ships one app; a second would change which boots.
    _root(monkeypatch, tmp_path, UART_BOARD, built=SHELLS + ("qemu_smoke",),
          extra_apps={"qemu_smoke": "name: qemu_smoke\nversion: '1'\n"
                                    "required_abi_version: 1\n"})
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile(["qemu_smoke"]), no_init=True)
    assert [p.name for p in (staging / "bin").iterdir()] == ["qemu_smoke.dap"]
    assert not (staging / "init.yaml.safe").exists()


# --- AC3 / Q4 --------------------------------------------------------------

def test_recovery_pin_without_transport_is_refused(monkeypatch, tmp_path):
    _root(monkeypatch, tmp_path, "board:\n  name: tb-safe\n  console: none\n" + PIN)
    with pytest.raises(SystemExit) as exc:
        flashimg._stage(tmp_path / "staging", BOARD, _profile())
    assert exc.value.code not in (0, None)
    msg = str(exc.value)
    assert BOARD in msg and "recovery_pin" in msg


def test_no_pin_and_no_transport_stages_no_safe_init(monkeypatch, tmp_path, capsys):
    # The implicit uart default is not a transport: on most boards UART0 has
    # no USB path, so only an explicit `console: uart` derives uart_shell.
    _root(monkeypatch, tmp_path, "board:\n  name: tb-safe\n")
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile())
    assert not (staging / "init.yaml.safe").exists()
    assert list((staging / "bin").iterdir()) == []
    out = capsys.readouterr().out
    assert sum("no /init.yaml.safe" in line for line in out.splitlines()) == 1


@pytest.mark.parametrize("board_yaml,expected", [
    (CDC_BOARD, "usb_shell"),
    (JTAG_BOARD, "jtag_shell"),
    ("board:\n  usb:\n    mode: jtag\n", "jtag_shell"),
    (UART_BOARD, "uart_shell"),
    ("board:\n  console: none\n", None),
    ("board:\n  name: x\n", None),
    # TinyUSB owns the PHY and CDC is off: bspgen's console defaults to none.
    ("board:\n  usb:\n    mode: otg\n", None),
    # No usb: section: the implicit console is uart, which is not explicit.
    ("board:\n  cpu: esp32s3\n", None),
    # Both CDC and USB-Serial-JTAG declared: the table's order decides, and
    # CDC comes first because TinyUSB owns the PHY (flashimg._SAFE_SHELLS).
    (CDC_BOARD.replace("console: none", "console: usb_jtag"), "usb_shell"),
    # Explicit UART console alongside USB-Serial-JTAG: JTAG comes first.
    ("board:\n  console: uart\n  usb:\n    mode: jtag\n", "jtag_shell"),
])
def test_derivation_rule(board_yaml, expected):
    import yaml
    assert flashimg.safe_init_app(yaml.safe_load(board_yaml)) == expected


# --- AC6 -------------------------------------------------------------------

@pytest.mark.parametrize("board_yaml,shell", [
    (JTAG_BOARD + PIN, "usb_shell"),
    (CDC_BOARD, "jtag_shell"),
])
@pytest.mark.parametrize("shell_built", [True, False])
def test_unusable_shell_is_refused_at_stage(monkeypatch, tmp_path, board_yaml, shell,
                                            shell_built):
    # Unbuilt is the real `dbt system flash` case: builder.py skips the app
    # and deletes its app.elf before staging runs.
    built = SHELLS if shell_built else tuple(s for s in SHELLS if s != shell)
    _root(monkeypatch, tmp_path, board_yaml, built=built)
    with pytest.raises(SystemExit) as exc:
        flashimg._stage(tmp_path / "staging", BOARD, _profile([shell], [shell]))
    msg = str(exc.value)
    assert shell in msg and BOARD in msg


@pytest.mark.parametrize("board_yaml,shell", [
    (JTAG_BOARD + PIN, "usb_shell"),
    (CDC_BOARD, "jtag_shell"),
])
def test_unusable_shell_is_refused_at_check(monkeypatch, tmp_path, capsys,
                                            board_yaml, shell):
    _root(monkeypatch, tmp_path, board_yaml)
    rc = system.check_profile(_profile([shell], [shell]))
    out = capsys.readouterr().out
    assert rc != 0
    bad = [line for line in out.splitlines() if "✗" in line and shell in line]
    assert bad and "tb-p" in bad[0] and BOARD in bad[0]


def test_capabilities_route_the_shells():
    jtag = {"board": {"console": "usb_jtag"}}
    cdc = {"board": {"usb": {"mode": "otg", "cdc": {"enabled": True}}}}
    assert capabilities.unavailable(["usb_cdc"], cdc) is None
    assert "usb_cdc" in capabilities.unavailable(["usb_cdc"], jtag)
    assert capabilities.unavailable(["usb_serial_jtag"], jtag) is None
    assert "usb_serial_jtag" in capabilities.unavailable(["usb_serial_jtag"], cdc)
    # builder.py skips the app on such a board instead of failing the build.
    with pytest.raises(capabilities.CapabilityNotApplicable):
        capabilities.resolve(["usb_cdc"], jtag, REPO_ROOT / "sdk")
    assert capabilities.resolve(["usb_serial_jtag"], jtag, REPO_ROOT / "sdk") == []


def test_shell_manifests_declare_their_transport():
    import yaml
    caps = {name: yaml.safe_load((REPO_ROOT / "apps" / "system" / name /
                                  "duneos.yaml").read_text()).get("capabilities")
            for name in ("usb_shell", "jtag_shell")}
    assert caps == {"usb_shell": ["usb_cdc"], "jtag_shell": ["usb_serial_jtag"]}


# --- AC5 -------------------------------------------------------------------

def test_check_refuses_recovery_pin_without_transport(monkeypatch, tmp_path, capsys):
    _root(monkeypatch, tmp_path, "board:\n  name: tb-safe\n  console: none\n" + PIN)
    assert system.check_profile(_profile()) != 0
    out = capsys.readouterr().out
    assert "recovery_pin" in out and BOARD in out


def test_check_refuses_a_safe_shell_with_no_manifest(monkeypatch, tmp_path, capsys):
    _root(monkeypatch, tmp_path, JTAG_BOARD + PIN)
    monkeypatch.setattr(system, "_app_map", lambda: {})
    assert system.check_profile(_profile()) != 0
    assert "jtag_shell" in capsys.readouterr().out


def test_check_accepts_a_safe_shell_the_profile_omits(monkeypatch, tmp_path):
    _root(monkeypatch, tmp_path, JTAG_BOARD + PIN)
    assert system.check_profile(_profile()) == 0


def _tracked_profiles() -> list[str]:
    return sorted(p.parent.name for p in (REPO_ROOT / "profiles").glob("*/profile.yaml"))


def _cli_check(monkeypatch, regenerated_root, profile: str) -> int:
    """`dbt system check --profile <name>` through dbt.cli.main(), never the
    tools/dbt.py bootstrap. sdkconfig.board is gitignored, so it is read from
    the bspgen output regenerated under tmp_path instead."""
    from dbt import cli

    def _sdkconfig(board):
        return (regenerated_root / "boards" / board /
                "sdkconfig.board").read_text().splitlines()

    monkeypatch.setattr(system, "_read_sdkconfig", _sdkconfig)
    monkeypatch.setattr(sys, "argv", ["dbt", "system", "check", "--profile", profile])
    with pytest.raises(SystemExit) as exc:
        cli.main()
    return exc.value.code


@pytest.mark.parametrize("profile", ["cardputer-default", "t-embed-gfx",
                                     "t-embed-recovery"])
def test_check_passes_named_profiles(monkeypatch, regenerated_root, profile):
    assert _cli_check(monkeypatch, regenerated_root, profile) == 0


# --- AC15 ------------------------------------------------------------------

@pytest.mark.parametrize("profile", _tracked_profiles())
def test_every_tracked_profile_passes_check(monkeypatch, regenerated_root, profile):
    assert _cli_check(monkeypatch, regenerated_root, profile) == 0


def test_check_refuses_usb_shell_on_a_board_without_cdc(monkeypatch, regenerated_root,
                                                       capsys):
    profile = system.load_profile("esp32s3-devkitc-default")
    profile["apps_flash"] = ["usb_shell"]
    profile["init_flash"] = [{"path": "/bin/usb_shell.dap", "restart": "always"}]
    monkeypatch.setattr(system, "_read_sdkconfig",
                        lambda b: (regenerated_root / "boards" / b /
                                   "sdkconfig.board").read_text().splitlines())
    assert system.check_profile(profile) != 0
    bad = [l for l in capsys.readouterr().out.splitlines()
           if "✗" in l and "usb_shell" in l]
    assert bad and "esp32s3-devkitc-default" in bad[0] and "esp32s3-devkitc" in bad[0]


# --- AC7 / AC9 / AC16 ------------------------------------------------------

def _stage_tracked(monkeypatch, tmp_path, profile_name: str) -> Path:
    return _stage_tracked_counted(monkeypatch, tmp_path, profile_name)[0]


def _stage_tracked_counted(monkeypatch, tmp_path,
                           profile_name: str) -> tuple[Path, int]:
    profile = system.load_profile(profile_name)
    board = profile["board"]
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", tmp_path)
    (tmp_path / "boards" / board).mkdir(parents=True)
    shutil.copyfile(REPO_ROOT / "boards" / board / "board.yaml",
                    tmp_path / "boards" / board / "board.yaml")
    link_icon_sources(tmp_path)
    entries = []
    for app_dir, is_bin in system.find_apps():
        fake = tmp_path / app_dir.relative_to(REPO_ROOT)
        (fake / "build").mkdir(parents=True)
        shutil.copyfile(app_dir / "duneos.yaml", fake / "duneos.yaml")
        (fake / "build" / "app.elf").write_bytes(b"\x7fELF")
        board_record.write(fake / "build", board)
        entries.append((fake, is_bin))
    monkeypatch.setattr(flashimg, "find_apps", lambda: entries)
    staging = tmp_path / "staging"
    n = flashimg._stage(staging, board, profile)
    return staging, n


def test_cardputer_default_safe_init_is_unchanged(monkeypatch, tmp_path):
    staging = _stage_tracked(monkeypatch, tmp_path, "cardputer-default")
    safe = (staging / "init.yaml.safe").read_text()
    assert _safe_paths(staging) == ["/bin/usb_shell.dap"]
    assert "restart: always" in safe
    _assert_every_safe_path_is_staged(staging)


@pytest.mark.parametrize("profile", ["t-embed-recovery", "t-embed-default"])
def test_t_embed_profiles_start_usb_shell(monkeypatch, tmp_path, profile):
    loaded = system.load_profile(profile)
    assert "jtag_shell" not in loaded["apps_flash"]
    assert "usb_shell" in loaded["apps_flash"]
    assert {"path": "/bin/usb_shell.dap", "restart": "always"} in loaded["init_flash"]
    staging = _stage_tracked(monkeypatch, tmp_path, profile)
    assert (staging / "bin" / "usb_shell.dap").is_file()
    assert "/bin/usb_shell.dap" in (staging / "init.yaml").read_text()
    assert _safe_paths(staging) == ["/bin/usb_shell.dap"]


def test_t_embed_gfx_gets_usb_shell_for_safe_mode(monkeypatch, tmp_path):
    staging = _stage_tracked(monkeypatch, tmp_path, "t-embed-gfx")
    assert _safe_paths(staging) == ["/bin/usb_shell.dap"]
    _assert_every_safe_path_is_staged(staging)
    gfx = (REPO_ROOT / "profiles" / "t-embed-gfx" / "profile.yaml").read_text()
    assert "no shell transport exists yet" not in gfx


@pytest.mark.parametrize("profile", ["t-embed-gfx", "t-embed-default",
                                     "cardputer-default"])
def test_staged_count_matches_bin(monkeypatch, tmp_path, profile):
    # `dbt system flash` prints this count; it must include the safe shell
    # staging adds when the profile omits it (t-embed-gfx).
    staging, n = _stage_tracked_counted(monkeypatch, tmp_path, profile)
    assert n == len(list((staging / "bin").glob("*.dap")))


# --- build_profile ---------------------------------------------------------

@pytest.mark.parametrize("board_yaml,shell", [
    (JTAG_BOARD + PIN, "jtag_shell"),
    (CDC_BOARD, "usb_shell"),
])
def test_build_profile_builds_the_safe_shell(monkeypatch, tmp_path,
                                             board_yaml, shell):
    import yaml
    from dbt import builder
    _root(monkeypatch, tmp_path, board_yaml, built=())
    built: list[str] = []
    monkeypatch.setattr(builder, "build_single",
                        lambda app_dir, *a, **k: built.append(app_dir.name) or builder.BUILT)
    rc = system.build_profile(_profile(), None, None, None,
                              yaml.safe_load(board_yaml), None)
    assert rc == 0
    assert built == [shell]


def test_build_profile_adds_no_shell_without_transport(monkeypatch, tmp_path):
    import yaml
    from dbt import builder
    board_yaml = "board:\n  name: tb-safe\n"
    _root(monkeypatch, tmp_path, board_yaml, built=())
    built: list[str] = []
    monkeypatch.setattr(builder, "build_single",
                        lambda app_dir, *a, **k: built.append(app_dir.name) or builder.BUILT)
    assert system.build_profile(_profile(), None, None, None,
                                yaml.safe_load(board_yaml), None) == 0
    assert built == []


def test_build_profile_does_not_build_the_safe_shell_twice(monkeypatch, tmp_path):
    import yaml
    from dbt import builder
    _root(monkeypatch, tmp_path, JTAG_BOARD + PIN, built=())
    built: list[str] = []
    monkeypatch.setattr(builder, "build_single",
                        lambda app_dir, *a, **k: built.append(app_dir.name) or builder.BUILT)
    assert system.build_profile(_profile(["jtag_shell"], ["jtag_shell"]),
                                None, None, None,
                                yaml.safe_load(JTAG_BOARD + PIN), None) == 0
    assert built == ["jtag_shell"]


def test_jtag_shell_reads_blocking():
    src = (REPO_ROOT / "apps" / "system" / "jtag_shell" / "jtag_shell.c").read_text()
    code = [l for l in src.splitlines() if l.lstrip().startswith("#define")]
    assert not any("SHELL_FLUSH_ON_START" in l for l in code)
    assert '"/dev/usbserjtag"' in src


@pytest.mark.parametrize("shell", ["jtag_shell", "usb_shell", "uart_shell"])
def test_serial_shell_never_keeps_a_stdio_fd(shell):
    # A captured run closes the global fd 1 before binding its sink there, so a
    # console at fd 1 would be closed under the shell (SHELL-01). The guard's
    # behaviour is host-tested by tests/host/test_shell_fd_guard.c; this pins
    # that every serial shell opens its console through it.
    src = (REPO_ROOT / "apps" / "system" / shell / f"{shell}.c").read_text()
    code = "\n".join(l for l in src.splitlines()
                     if not l.lstrip().startswith(("*", "/*", "//")))
    assert "parked" not in code
    main = code.split("void app_main(void)", 1)[1]
    assert "shell_open_above_stdio(" in main
    assert "open(" not in main.replace("shell_open_above_stdio(", "")
