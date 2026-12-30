"""ASSETS-01 — flash keeps no images but the generic icons; the rest goes to the SD.

Everything is built under tmp_path: app trees, board etc/ art, SD roots, staging
trees. The only repo files read are tracked ones (the icon SVG sources, the board
and profile YAML, the manifests, ci.yml). Entry is through the dbt modules with
tools/ on sys.path, never through tools/dbt.py (CLAUDE.md, LEG-38).
"""

import struct
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import board_facts, ci_matrix, cli, flashimg, icons, system  # noqa: E402
from dbt import board_record  # noqa: E402
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402

BOARD = "tb-gfx"
PANEL_HEIGHT = 135
SIZES = board_facts.icon_sizes_for_screen(240, PANEL_HEIGHT)
DR_MAGIC = 0xD12E
BLOCK = 4096

BOARDS_WITH_SPLASH = ("m5stack-cardputer", "lilygo-t-embed-cc1101")
# every theme x displayed size x (7 category icons, application, snake_icon), and the
# one icons.pack of each theme
CACHE_IMAGES = len(icons.load_themes(REPO_ROOT)) * (len(SIZES) * 9 + 1)
OWNER_FLASH_PROFILES = ("cardputer-default", "cardputer-full", "cardputer-net",
                        "t-embed-default", "t-embed-gfx")
# test_share: the board-run probe of `data:` in the sysbin (APP-DATA-01 AC18/AC19); a card-less
# board has nowhere else to hold its data, and the owner may drop it after the run.
# recover: the supervisor's fallback screen (ADR 031 addendum); the SD may be what failed.
NON_SYSTEM_FLASH_APPS = {"splash", "launcher", "settings", "wifi", "bqinfo", "bqprov", "recover"}
FLASH_APP_EXEMPTIONS = {"cardputer-full": {"test_share"}}


# --- fixtures ----------------------------------------------------------------

def _dr_magic(path: Path) -> int:
    return struct.unpack_from("<H", path.read_bytes(), 0)[0]


def _make_tree(tmp_path: Path, monkeypatch) -> dict:
    """A repo root holding one board with a panel and splash art, the tracked icon
    sources, and one built app (`snake`) declaring an icon_svg."""
    from PIL import Image

    root = tmp_path / "root"
    write_board(root, BOARD, PANEL_HEIGHT)
    link_icon_sources(root)
    board = root / "boards" / BOARD
    (board / "etc" / "splash").mkdir(parents=True)
    (board / "etc" / "splash" / "config.yaml").write_text(
        "logo: /sd/etc/splash/logo.dr\nduration_ms: 2000\n")
    Image.new("RGB", (64, 32), (200, 100, 20)).save(board / "etc" / "splash" / "logo.png")
    (board / "etc" / "splash" / "skip.example").write_text("x")

    app_dir = root / "apps" / "snake"
    (app_dir / "build").mkdir(parents=True)
    (app_dir / "build" / "app.elf").write_bytes(b"\x7fELF" + b"\0" * 124)
    board_record.write(app_dir / "build", BOARD)

    svg = (REPO_ROOT / "apps" / "user" / "snake" / "icon.svg").read_text(encoding="utf-8")
    manifests = {"snake": (app_dir, {"name": "snake", "icon": "snake_icon",
                                     "category": "games", "icon_svg": svg})}
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(flashimg, "_manifests_by_name", lambda: manifests)
    return {"root": root, "app_dir": app_dir}


def _profile(apps_flash=("snake",), apps_sd=()):
    return {"name": "p", "board": BOARD, "apps_flash": list(apps_flash),
            "apps_sd": list(apps_sd), "init_flash": [], "init_sd": []}


# --- AC4 ---------------------------------------------------------------------

@pytest.mark.parametrize("board", BOARDS_WITH_SPLASH)
def test_splash_logo_points_at_the_sd(board):
    text = (REPO_ROOT / "boards" / board / "etc" / "splash" / "config.yaml").read_text()
    assert "logo: /sd/etc/splash/logo.dr" in text.splitlines()


# --- AC5 ---------------------------------------------------------------------

def test_stage_puts_no_image_in_flash_but_the_generic_icons(tmp_path, monkeypatch):
    tree = _make_tree(tmp_path, monkeypatch)
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile(), no_init=True)

    drs = sorted(p.relative_to(staging).as_posix() for p in staging.rglob("*.dr"))
    allowed = sorted(f"share/icons/{icons.DEFAULT_THEME}/{s}/application.dr" for s in SIZES)
    assert drs == allowed
    assert not list(staging.rglob("*.png"))
    assert (staging / "etc" / "splash" / "config.yaml").is_file()
    assert not (staging / "etc" / "splash" / "skip.example").exists()
    assert (staging / "bin" / "snake.dap").is_file()
    assert tree["app_dir"].joinpath("build", "app.elf").is_file()


def test_a_board_with_no_card_slot_has_every_icon_in_flash(tmp_path, monkeypatch):
    tree = _make_tree(tmp_path, monkeypatch)
    path = tree["root"] / "boards" / BOARD / "board.yaml"
    board = yaml.safe_load(path.read_text())
    board.get("board", board)["has_sd"] = False
    path.write_text(yaml.safe_dump(board))
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile(), no_init=True)

    for theme in icons.load_themes(REPO_ROOT):
        for size in SIZES:
            for name in ("snake_icon", "cat_games", icons.GENERIC_ICON):
                assert icons.image_path(staging, theme.name, size, name).is_file()


# --- AC6 ---------------------------------------------------------------------

class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def test_system_deploy_writes_the_assets_with_no_apps_sd(tmp_path, monkeypatch):
    _make_tree(tmp_path, monkeypatch)
    profile = _profile()
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", profile))
    monkeypatch.setattr(system, "_app_map", lambda: {})
    sd = tmp_path / "sd"
    sd.mkdir()

    with pytest.raises(SystemExit) as exc:
        cli.cmd_system_deploy(_Args(sd_path=str(sd), profile="p"))
    assert exc.value.code == 0

    icon = icons.image_path(sd, icons.DEFAULT_THEME, SIZES[0], "snake_icon")
    logo = sd / "etc" / "splash" / "logo.dr"
    assert icon.is_file() and _dr_magic(icon) == DR_MAGIC
    assert logo.is_file() and _dr_magic(logo) == DR_MAGIC
    assert not (sd / "etc" / "splash" / "logo.png").exists()
    assert (sd / "init.yaml").is_file()


def test_upper_case_images_go_to_the_sd_and_never_to_flash(tmp_path, monkeypatch):
    tree = _make_tree(tmp_path, monkeypatch)
    splash = tree["root"] / "boards" / BOARD / "etc" / "splash"
    (splash / "logo.png").rename(splash / "LOGO.PNG")
    (splash / "extra.DR").write_bytes(b"\xd1\x2e" + b"\0" * 30)

    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, _profile(), no_init=True)
    assert not [p for p in (staging / "etc").rglob("*") if p.suffix.lower() in (".png", ".dr")]

    sd = tmp_path / "sd"
    written = flashimg.stage_sd_assets(sd, BOARD, _profile())
    assert _dr_magic(sd / "etc" / "splash" / "LOGO.dr") == DR_MAGIC
    assert (sd / "etc" / "splash" / "extra.DR").is_file()
    assert not list((sd / "etc").rglob("*.PNG"))
    assert written == CACHE_IMAGES + 2   # the icon cache, LOGO.dr, extra.DR


def test_stage_sd_assets_counts_only_what_it_wrote(tmp_path, monkeypatch):
    _make_tree(tmp_path, monkeypatch)
    sd = tmp_path / "sd"
    stale = sd / "etc" / "stale" / "old.dr"
    stale.parent.mkdir(parents=True)
    stale.write_bytes(b"x")
    assert flashimg.stage_sd_assets(sd, BOARD, _profile()) == CACHE_IMAGES + 1   # + logo


def test_deploy_leaves_a_users_own_png_under_sd_etc_untouched(tmp_path, monkeypatch):
    _make_tree(tmp_path, monkeypatch)
    sd = tmp_path / "sd"
    mine = sd / "etc" / "mine" / "wallpaper.png"
    mine.parent.mkdir(parents=True)
    mine.write_bytes(b"\x89PNG user data")

    flashimg.stage_sd_assets(sd, BOARD, _profile())

    assert mine.read_bytes() == b"\x89PNG user data"
    assert not (sd / "etc" / "mine" / "wallpaper.dr").exists()
    assert _dr_magic(sd / "etc" / "splash" / "logo.dr") == DR_MAGIC


def test_sd_cache_holds_the_icons_of_flash_and_sd_apps_only(tmp_path, monkeypatch):
    _make_tree(tmp_path, monkeypatch)
    sd = tmp_path / "sd"
    flashimg.stage_sd_assets(sd, BOARD, _profile(apps_flash=[], apps_sd=["snake"]))
    assert icons.image_path(sd, icons.DEFAULT_THEME, SIZES[0], "snake_icon").is_file()

    other = tmp_path / "other"
    flashimg.stage_sd_assets(other, BOARD, _profile(apps_flash=[], apps_sd=[]))
    assert not list(other.rglob("snake_icon.dr"))
    assert icons.image_path(other, icons.DEFAULT_THEME, SIZES[0], "cat_games").is_file()


def test_release_catalogue_apps_staged_on_the_sd_get_their_icon(tmp_path, monkeypatch):
    _make_tree(tmp_path, monkeypatch)
    sd = tmp_path / "sd"
    (sd / "apps").mkdir(parents=True)
    (sd / "apps" / "snake.dap").write_bytes(b"\x7fELF")
    (sd / "apps" / "index.json").write_text("{}")

    flashimg.stage_sd_assets(sd, BOARD, _profile(apps_flash=[], apps_sd=[]))

    for size in SIZES:
        assert icons.image_path(sd, icons.DEFAULT_THEME, size, "snake_icon").is_file()


# --- SETTINGS-08: wallpapers -------------------------------------------------

def _add_wallpaper(tree: dict, width: int, height: int, src=(500, 200)) -> None:
    from PIL import Image

    root = tree["root"]
    (root / "boards" / BOARD / "board_config.h").write_text(
        f"#define DUNEOS_DISPLAY_WIDTH {width}\n#define DUNEOS_DISPLAY_HEIGHT {height}\n")
    wall = root / "assets" / "wallpapers"
    wall.mkdir(parents=True)
    Image.new("RGB", src, (30, 90, 160)).save(wall / "sky.png")


@pytest.mark.parametrize("panel", [(240, 135), (320, 170)])
def test_wallpapers_are_staged_at_exactly_the_panel_size(tmp_path, monkeypatch, panel):
    tree = _make_tree(tmp_path, monkeypatch)
    _add_wallpaper(tree, *panel)
    sd = tmp_path / "sd"

    written = flashimg.stage_sd_assets(sd, BOARD, _profile())

    dr = sd / "share" / "wallpapers" / "sky.dr"
    magic, w, h, fmt = struct.unpack_from("<4H", dr.read_bytes(), 0)
    assert (magic, w, h, fmt) == (DR_MAGIC, panel[0], panel[1], 0)
    assert dr.stat().st_size == 8 + panel[0] * panel[1] * 2
    assert sorted(p.name for p in dr.parent.iterdir()) == ["sky.dr"]
    assert written == CACHE_IMAGES + 1 + 1   # the icon cache, the logo, the wallpaper


def test_wallpapers_never_reach_the_sysbin_staging_tree(tmp_path, monkeypatch):
    tree = _make_tree(tmp_path, monkeypatch)
    _add_wallpaper(tree, 240, 135)
    staging = tmp_path / "staging"

    flashimg._stage(staging, BOARD, _profile(), no_init=True)

    assert not (staging / "share" / "wallpapers").exists()
    assert not [p for p in staging.rglob("*") if "sky" in p.name]


def test_the_repo_ships_exactly_one_wallpaper_sample():
    tracked = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "--", "assets/wallpapers"],
        capture_output=True, text=True, check=True).stdout.split()
    assert len(tracked) == 1 and tracked[0].endswith(".png")
    blob = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":{tracked[0]}"],
        capture_output=True, check=True).stdout
    assert blob.startswith(b"\x89PNG") and len(blob) < 64 * 1024


# --- AC8, AC9 ----------------------------------------------------------------

def _tree_of_small_files(path: Path, n: int) -> Path:
    path.mkdir()
    for i in range(n):
        (path / f"f{i:03}.bin").write_bytes(b"\xa5" * 300)
    return path


def test_size_check_reports_overflow_the_raw_total_hides(tmp_path, capsys):
    capacity = 16 * BLOCK
    staging = _tree_of_small_files(tmp_path / "s", 40)
    assert flashimg._staged_bytes(staging) < capacity // 4

    assert system.check_sysbin_fit(staging, capacity) == 1
    assert "OVERFLOW" in capsys.readouterr().out


def test_size_check_reports_used_and_total_blocks(tmp_path, capsys):
    capacity = 64 * BLOCK
    staging = _tree_of_small_files(tmp_path / "s", 8)
    used, total = flashimg.pack_usage(staging, capacity)
    assert total == capacity // BLOCK == 64
    assert used > 8                          # each file occupies a block

    assert system.check_sysbin_fit(staging, capacity) == 0
    assert f"{used}/{total} blocks" in capsys.readouterr().out


def test_size_check_geometry_is_the_images(tmp_path):
    staging = _tree_of_small_files(tmp_path / "s", 8)
    capacity = 64 * BLOCK
    flashimg._create_image(staging, tmp_path / "out.bin", capacity, BOARD, "p")
    assert (tmp_path / "out.bin").stat().st_size == capacity
    assert flashimg.pack_usage(staging, capacity)[1] == capacity // BLOCK


def test_below_the_margin_is_a_warning_and_passes(tmp_path, capsys):
    capacity = 32 * BLOCK
    margin = system.margin_blocks(32)
    staging = tmp_path / "s"
    n = 0
    while True:                              # grow until free < margin but it still packs
        _tree_of_small_files(tmp_path / f"t{n}", n)
        usage = flashimg.pack_usage(tmp_path / f"t{n}", capacity)
        assert usage is not None, "never reached the margin band"
        if 32 - usage[0] < margin:
            staging = tmp_path / f"t{n}"
            break
        n += 1
    assert system.check_sysbin_fit(staging, capacity) == 0
    out = capsys.readouterr().out
    assert "OVERFLOW" not in out
    assert f"{system.SYSBIN_MARGIN_PERCENT}%" in out
    assert f"{margin}-block margin" in out


def test_enough_free_blocks_passes(tmp_path):
    capacity = 64 * BLOCK
    assert system.check_sysbin_fit(_tree_of_small_files(tmp_path / "s", 2), capacity) == 0


def test_the_margin_constant_is_defined_once():
    text = (REPO_ROOT / "tools" / "dbt" / "system.py").read_text(encoding="utf-8")
    assert text.count("SYSBIN_MARGIN_PERCENT = ") == 1
    flash = (REPO_ROOT / "tools" / "dbt" / "flashimg.py").read_text(encoding="utf-8")
    assert "MARGIN" not in flash
    assert system.margin_blocks(256) == 26   # 10 % of 256 rounded up


def test_system_size_exits_non_zero_when_the_sysbin_does_not_pack(
        tmp_path, monkeypatch, capsys):
    staging_src = _tree_of_small_files(tmp_path / "src", 40)
    capacity = 16 * BLOCK

    def fake_stage(staging_dir, board, profile, **kw):
        for f in staging_src.iterdir():
            (staging_dir / f.name).write_bytes(f.read_bytes())
        return 0

    monkeypatch.setattr(flashimg, "_stage", fake_stage)
    monkeypatch.setattr(system, "parse_partition_sizes",
                        lambda board: {"sysbin": capacity})
    monkeypatch.setattr(system, "compute_image_sizes", lambda p: {
        "kernel_size": 0, "kernel_max": 0, "per_app_flash": [], "per_app_sd": [],
        "sd_total": 0, "flash_max": capacity, "flash_total": 0})
    monkeypatch.setattr(system, "resolve_profile", lambda explicit: ("p", _profile()))

    with pytest.raises(SystemExit) as exc:
        cli.cmd_system_size(_Args(profile="p"))
    assert exc.value.code == 1
    assert "the image needs" in capsys.readouterr().out


# --- AC10 --------------------------------------------------------------------

def test_every_kernel_board_with_an_app_profile_is_in_the_pack_matrix():
    matrix = ci_matrix.discover(REPO_ROOT)
    boards = set()
    for path in (REPO_ROOT / "profiles").glob("*/profile.yaml"):
        prof = yaml.safe_load(path.read_text(encoding="utf-8"))
        if prof["board"] in matrix["kernel_boards"] and (
                prof.get("apps_flash") or prof.get("apps_sd")):
            boards.add(prof["board"])
    assert boards
    assert set(matrix["pack_boards"]) == boards
    assert "lilygo-t-embed-cc1101" in matrix["pack_boards"]
    assert "pack_boards" in ci_matrix.NON_EMPTY_KEYS


def test_a_board_whose_profiles_list_no_app_is_not_packed(tmp_path):
    for name in ("with-apps", "bare"):
        board = tmp_path / "boards" / name
        board.mkdir(parents=True)
        (board / "board.yaml").write_text(
            yaml.safe_dump({"board": {"name": name, "cpu": "esp32s3"}}))
    arch = tmp_path / "arch" / "xtensa_esp32s3"
    arch.mkdir(parents=True)
    (arch / "arch.cmake").write_text("")
    for name, board, flash in (("p-apps", "with-apps", ["snake"]),
                               ("p-bare", "bare", [])):
        prof = tmp_path / "profiles" / name
        prof.mkdir(parents=True)
        (prof / "profile.yaml").write_text(yaml.safe_dump(
            {"name": name, "board": board, "apps_flash": flash, "apps_sd": []}))

    matrix = ci_matrix.discover(tmp_path)
    assert "bare" in matrix["kernel_boards"]
    assert matrix["pack_boards"] == ["with-apps"]


def test_ci_builds_the_board_union_once_then_sizes_every_profile_with_a_failing_step():
    workflow = yaml.safe_load(
        (REPO_ROOT / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8"))
    job = workflow["jobs"]["profile-pack"]
    assert job["strategy"]["matrix"]["board"] == (
        "${{ fromJSON(needs.discover.outputs.pack_boards) }}")
    runs = [step.get("run", "") for step in job["steps"]]
    assert sum("system build --board" in r for r in runs) == 1
    assert not any("system build --profile" in r for r in runs)
    size = [r for r in runs if "system size --profile" in r]
    assert len(size) == 1
    assert "|| rc=1" in size[0] and "exit $rc" in size[0]
    assert "continue-on-error" not in job
    assert not any(step.get("continue-on-error") for step in job["steps"])
    assert "pack_boards" in workflow["jobs"]["discover"]["outputs"]


def test_the_size_gate_is_not_duplicated_in_apps_build():
    workflow = yaml.safe_load(
        (REPO_ROOT / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8"))
    steps = workflow["jobs"]["apps-build"]["steps"]
    assert not any("system size" in s.get("run", "") for s in steps)


def test_board_union_profile_builds_each_app_of_the_board_once(monkeypatch):
    profiles = {
        "a": {"name": "a", "board": "b1", "apps_flash": ["x", "y"], "apps_sd": ["z"]},
        "b": {"name": "b", "board": "b1", "apps_flash": ["y", "w"], "apps_sd": []},
        "c": {"name": "c", "board": "b2", "apps_flash": ["other"], "apps_sd": []},
    }
    monkeypatch.setattr(system, "list_profiles",
                        lambda: [Path(f"/p/{n}/profile.yaml") for n in profiles])
    monkeypatch.setattr(system, "load_profile", lambda n: profiles[n])
    union = system.board_union_profile("b1")
    assert union["apps_flash"] == ["x", "y", "w"]
    assert union["apps_sd"] == ["z"]
    with pytest.raises(SystemExit):
        system.board_union_profile("nope")


def test_an_unbuilt_profile_app_fails_the_size_gate(tmp_path, monkeypatch, capsys):
    tree = _make_tree(tmp_path, monkeypatch)
    ghost = tree["root"] / "apps" / "ghost"
    ghost.mkdir()
    manifests = flashimg._manifests_by_name()
    manifests["ghost"] = (ghost, {"name": "ghost"})
    monkeypatch.setattr(system, "parse_partition_sizes",
                        lambda board: {"sysbin": 64 * BLOCK})

    assert system.check_profile_sysbin(_profile(apps_flash=["snake"])) == 0
    capsys.readouterr()
    assert system.check_profile_sysbin(_profile(apps_flash=["snake", "ghost"])) == 1
    out = capsys.readouterr().out
    assert "ghost" in out and "not built" in out


# --- AC11 --------------------------------------------------------------------

def _profile_yaml(name: str) -> dict:
    return expand_doc(yaml.safe_load(
        (REPO_ROOT / "profiles" / name / "profile.yaml").read_text(encoding="utf-8")))


def _system_app_names() -> set[str]:
    names = set()
    for path in (REPO_ROOT / "apps" / "system").rglob("duneos.yaml"):
        names.add(yaml.safe_load(path.read_text(encoding="utf-8"))["name"])
    return names


@pytest.mark.parametrize("name", OWNER_FLASH_PROFILES)
def test_flash_holds_only_boot_critical_apps(name):
    allowed = (_system_app_names() | NON_SYSTEM_FLASH_APPS
               | FLASH_APP_EXEMPTIONS.get(name, set()))
    stray = [a for a in _profile_yaml(name)["apps_flash"] if a not in allowed]
    assert stray == [], f"{name}: not boot-critical, belongs on the SD: {stray}"


def test_settings_is_in_flash_where_the_launcher_needs_it():
    for name in ("cardputer-full", "t-embed-gfx"):
        assert "settings" in _profile_yaml(name)["apps_flash"]


@pytest.mark.parametrize("name", OWNER_FLASH_PROFILES)
def test_reboot_and_usbmode_are_in_flash(name):
    flash = _profile_yaml(name)["apps_flash"]
    assert "reboot" in flash and "usbmode" in flash


# These profiles have a shell and no usbmode on purpose: their boards enable no TinyUSB CDC
# port (the plain ESP32s have no USB peripheral at all),
# so the group skips usbmode there (it declares `usb_cdc`). The exemption is checked against
# board.yaml below so it cannot outlive that fact.
USBMODE_EXEMPT = {"kincony-a16-default": "kincony-A16",
                  "m5stack-core-default": "m5stack-core",
                  "m5stack-core-netram": "m5stack-core",
                  "m5stack-core-led": "m5stack-core",
                  "lilygo-t-watch-2020-v1-default": "lilygo-t-watch-2020-v1"}


def _shell_profiles_that_are_not_recovery() -> list[str]:
    names = []
    for path in sorted((REPO_ROOT / "profiles").glob("*/profile.yaml")):
        name = path.parent.name
        flash = _profile_yaml(name)["apps_flash"]
        if "recovery" in name or not any(a.endswith("_shell") for a in flash):
            continue
        names.append(name)
    return names


@pytest.mark.parametrize("name", _shell_profiles_that_are_not_recovery())
def test_every_profile_with_a_shell_keeps_usbmode_in_flash(name):
    if name in USBMODE_EXEMPT:
        return
    assert "usbmode" in _profile_yaml(name)["apps_flash"]


def test_the_usbmode_exemption_is_a_board_with_no_usb_cdc():
    from dbt.capabilities import board_has_usb_cdc
    for profile, board in USBMODE_EXEMPT.items():
        assert _profile_yaml(profile)["board"] == board
        cfg = yaml.safe_load(
            (REPO_ROOT / "boards" / board / "board.yaml").read_text(encoding="utf-8"))
        assert not board_has_usb_cdc(cfg), board
        assert "usbmode" not in _profile_yaml(profile)["apps_flash"]


def test_bq27220_tools_stay_in_flash_on_the_gfx_tembed():
    flash = _profile_yaml("t-embed-gfx")["apps_flash"]
    assert "bqinfo" in flash and "bqprov" in flash and "wifi" in flash


def test_the_moved_apps_are_deployed_to_the_sd():
    assert {"hello_world", "test_exit"} <= set(_profile_yaml("t-embed-default")["apps_sd"])
    assert {"gfx_demo", "waves", "snake", "tetris", "wifiscan"} <= set(
        _profile_yaml("t-embed-gfx")["apps_sd"])


@pytest.mark.parametrize(
    "name", sorted(ci_matrix.discover(REPO_ROOT)["check_profiles"]))
def test_system_check_passes_for_every_profile(name, monkeypatch, regenerated_root):
    monkeypatch.setattr(system, "_read_sdkconfig",
                        lambda b: (regenerated_root / "boards" / b /
                                   "sdkconfig.board").read_text().splitlines())
    assert system.check_profile(system.load_profile(name)) == 0
