"""Named app groups for image profiles: the definition, the one expansion and what
every `dbt system` verb does with it.

Every repo root, board, app and group is built under tmp_path. The tracked files
read are the group and profile YAML, from the git index (LEG-38). Entry is through
the dbt modules and dbt.cli.main(), never through tools/dbt.py.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import (board_record, builder, cli, deploy, flashimg, profile_groups,  # noqa: E402
                 requires, system, tui)
from dbt.tests.icon_tree import link_icon_sources, write_board  # noqa: E402
from dbt.tests.profile_index import tracked_groups_root  # noqa: E402

BLOCK = 4096
BOARD = "tb"
NO_DISPLAY_BOARD = "tn"
APPS = ("x", "y", "a", "b")


def git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          text=True, check=True).stdout


def blob(path: str) -> str:
    return git("show", f":{path}")


def write_group(root: Path, name: str, members, **extra) -> Path:
    path = root / "profiles" / "groups" / f"{name}.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    doc = {"name": name, "description": f"{name} group", "members": members, **extra}
    path.write_text(yaml.safe_dump(doc))
    return path


class Env:
    def __init__(self, root, dirs, manifests):
        self.root, self.dirs, self.manifests = root, dirs, manifests


def make_env(monkeypatch, tmp_path, board=BOARD, apps=APPS, caps=None, groups=None,
             elf_size=64):
    """A stand-in repo: two boards, built fixture apps, the groups, and every
    module that reads the root pointed at it."""
    root = tmp_path / "root"
    write_board(root, BOARD, 135)
    write_board(root, NO_DISPLAY_BOARD, None)
    link_icon_sources(root)
    for name, members in (groups if groups is not None else {"g": ["a", "b"]}).items():
        write_group(root, name, members)
    dirs, manifests = {}, {}
    for name in apps:
        app = root / "apps" / name
        (app / "build").mkdir(parents=True)
        (app / "build" / "app.elf").write_bytes(b"\x7fELF" + bytes(elf_size))
        board_record.write(app / "build", board)
        dirs[name] = app
        manifests[name] = {"name": name, "permissions": 0, **(caps or {}).get(name, {})}
    monkeypatch.setattr(system, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "PROFILES_DIR", root / "profiles")
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "_app_map", lambda: dirs)
    monkeypatch.setattr(system, "load_manifest", lambda p: manifests[p.name])
    monkeypatch.setattr(system, "validate_manifest", lambda m: None)
    monkeypatch.setattr(system, "check_app", lambda *a: [])
    monkeypatch.setattr(system, "_read_sdkconfig", lambda b: [])
    monkeypatch.setattr(flashimg, "_manifests_by_name",
                        lambda: {n: (dirs[n], manifests[n]) for n in dirs})
    profile_groups._MEMO.clear()
    return Env(root, dirs, manifests)


def profile(board=BOARD, name="p", flash=None, sd=None, **extra):
    return {"name": name, "board": board,
            "apps_flash": ["x", {"group": "g"}, "y"] if flash is None else flash,
            "apps_sd": sd or [], "init_flash": [], "init_sd": [], **extra}


def write_profile(env: Env, prof: dict) -> None:
    path = env.root / "profiles" / prof["name"] / "profile.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(yaml.safe_dump(prof))


class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


# --- AC1 ---------------------------------------------------------------------

def test_a_group_definition_loads_its_members_in_declared_order(monkeypatch, tmp_path):
    env = make_env(monkeypatch, tmp_path, groups={})
    write_group(env.root, "ab", ["beta", "alpha"], excluded={"gamma": "needs a display"})
    group = profile_groups.read_group(env.root, "ab")
    assert group["members"] == ["beta", "alpha"]
    assert group["excluded"] == {"gamma": "needs a display"}
    assert profile_groups.read_group(env.root, "nope") is None
    assert profile_groups.group_names(env.root) == ["ab"]


@pytest.mark.parametrize("text, field", [
    ("description: d\nmembers: [a]\n", "name"),
    ("name: g\nmembers: a\n", "members"),
    ("name: g\nmembers: [a, b, a]\n", "members"),
    ("name: g\nmembers: [a, 3]\n", "members"),
    ("name: other\nmembers: [a]\n", "name"),
    ("name: g\nmembers: [a]\nexcluded: [sh]\n", "excluded"),
])
def test_a_malformed_definition_exits_naming_the_file_and_the_field(
        monkeypatch, tmp_path, text, field):
    env = make_env(monkeypatch, tmp_path, groups={})
    path = env.root / "profiles" / "groups" / "g.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    with pytest.raises(SystemExit) as exc:
        profile_groups.read_group(env.root, "g")
    message = str(exc.value)
    assert str(path) in message and f"field '{field}'" in message


# --- AC2 ---------------------------------------------------------------------

def test_the_group_is_spliced_in_place_in_apps_flash(monkeypatch, tmp_path):
    make_env(monkeypatch, tmp_path)
    prof = profile()
    assert profile_groups.apps_flash(prof) == ["x", "a", "b", "y"]
    assert profile_groups.apps_sd(prof) == []
    assert prof["apps_flash"][1] == {"group": "g"}


def test_the_group_is_spliced_in_place_in_apps_sd(monkeypatch, tmp_path):
    make_env(monkeypatch, tmp_path)
    prof = profile(flash=["x"], sd=["y", {"group": "g"}])
    assert profile_groups.apps_sd(prof) == ["y", "a", "b"]
    assert profile_groups.apps_flash(prof) == ["x"]


def test_an_app_named_twice_appears_once_and_is_not_a_duplicate(monkeypatch, tmp_path, capsys):
    make_env(monkeypatch, tmp_path)
    prof = profile(flash=["a", {"group": "g"}, "x"])
    assert profile_groups.apps_flash(prof) == ["a", "b", "x"]
    assert system.check_profile(prof) == 0
    assert "more than once" not in capsys.readouterr().out


def test_an_exclusion_leaves_the_member_out(monkeypatch, tmp_path):
    make_env(monkeypatch, tmp_path)
    prof = profile(flash=[{"group": "g", "exclude": ["a"]}, "x"])
    assert profile_groups.apps_flash(prof) == ["b", "x"]


def test_flash_wins_when_an_app_is_in_both_lists_after_expansion(monkeypatch, tmp_path, capsys):
    make_env(monkeypatch, tmp_path)
    prof = profile(flash=["a"], sd=[{"group": "g"}, "y"])
    assert profile_groups.apps_flash(prof) == ["a"]
    assert profile_groups.apps_sd(prof) == ["b", "y"]
    assert system.check_profile(prof) == 0
    assert "'a' is in apps_flash and apps_sd of profile 'p'" in capsys.readouterr().out


# --- AC3 ---------------------------------------------------------------------

def test_every_verb_sees_the_expansion(monkeypatch, tmp_path, capsys):
    env = make_env(monkeypatch, tmp_path)
    prof = profile()
    write_profile(env, prof)

    assert system.check_profile(prof) == 0
    assert "4 apps in /bin" in capsys.readouterr().out

    built = []

    class Result:
        built = True
        skipped = False

    monkeypatch.setattr(builder, "build_single",
                        lambda app_dir, *a: built.append(app_dir.name) or Result())
    assert system.build_profile(prof, None, None, None, {}, None) == 0
    assert built == ["x", "a", "b", "y"]

    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, prof, no_init=True)
    assert sorted(p.name for p in (staging / "bin").iterdir()) == [
        "a.dap", "b.dap", "x.dap", "y.dap"]

    monkeypatch.setattr(system, "parse_partition_sizes", lambda board: {"sysbin": 64 * BLOCK})
    monkeypatch.setattr(system, "app_elf_size", lambda name: 100)
    monkeypatch.setattr(system, "kernel_image_size", lambda board: 0)
    sizes = system.compute_image_sizes(prof)
    assert sorted(n for n, _ in sizes["per_app_flash"]) == ["a", "b", "x", "y"]

    capsys.readouterr()
    system.report_diff(prof, profile(flash=["x", "y"]))
    out = capsys.readouterr().out
    assert re.search(r"- a\s+\(in p only\)", out) and re.search(r"- b\s+\(in p only\)", out)

    union = system.board_union_profile(BOARD)
    assert union["apps_flash"] == ["x", "a", "b", "y"]


def test_system_deploy_copies_a_group_referenced_from_apps_sd(monkeypatch, tmp_path):
    env = make_env(monkeypatch, tmp_path)
    prof = profile(flash=["x"], sd=[{"group": "g"}])
    write_profile(env, prof)
    monkeypatch.setattr(deploy, "load_manifest", lambda d: {"name": d.name})
    monkeypatch.setattr(requires, "warn_unmet", lambda *a: None)
    monkeypatch.setattr(requires, "load_board_cfg", lambda *a: {})
    monkeypatch.setattr(flashimg, "stage_sd_tree", lambda p, stage, put: (put(stage), 0)[1])
    sd = tmp_path / "sd"
    sd.mkdir()
    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "deploy", "--profile", "p", "--to", str(sd)])
    assert exc.value.code == 0
    assert (sd / "apps" / "a.dap").is_file() and (sd / "apps" / "b.dap").is_file()
    assert not (sd / "apps" / "x.dap").exists()


def test_load_profile_keeps_the_reference_and_the_accessors_expand_it(monkeypatch, tmp_path):
    env = make_env(monkeypatch, tmp_path)
    write_profile(env, profile())
    loaded = system.load_profile("p")
    assert loaded["apps_flash"][1] == {"group": "g"}
    assert profile_groups.apps_flash(loaded) == ["x", "a", "b", "y"]


# --- AC4 ---------------------------------------------------------------------

RAW_READ = re.compile(r"""(\.get\(\s*["']apps_(flash|sd)["']|\[\s*["']apps_(flash|sd)["']\s*\])""")
RAW_ALLOWED = {
    "tools/dbt/profile_groups.py": re.compile(r".*"),
    "tools/dbt/ci_matrix.py": re.compile(r"expanded_names\("),
    "tools/dbt/tui.py": re.compile(r"raw_(flash|sd)\s*="),
}


def raw_readers(files: dict[str, str]) -> list[str]:
    found = []
    for path, text in files.items():
        allowed = RAW_ALLOWED.get(path)
        for number, line in enumerate(text.splitlines(), 1):
            if RAW_READ.search(line) and not (allowed and allowed.search(line)):
                found.append(f"{path}:{number}: {line.strip()}")
    return found


def test_no_module_reads_a_profiles_app_lists_raw():
    files = {}
    for line in git("ls-files", "-s", "tools/dbt/*.py").splitlines():
        meta, path = line.split("\t")
        if "/" in path[len("tools/dbt/"):]:
            continue
        files[path] = git("cat-file", "blob", meta.split()[1])
    assert files, "no tracked tools/dbt module found"
    assert raw_readers(files) == []


def test_the_raw_reader_check_catches_a_new_reader():
    fake = {"tools/dbt/new.py": 'x = profile.get("apps_flash", [])\ny = p["apps_sd"]\n',
            "tools/dbt/system.py": 'for k in ("apps_flash", "apps_sd"):\n    pass\n'}
    assert len(raw_readers(fake)) == 2


# --- AC6 ---------------------------------------------------------------------

def _error_case(monkeypatch, tmp_path, case):
    env = make_env(monkeypatch, tmp_path)
    if case == "unknown":
        return profile(flash=[{"group": "nope"}]), ["'p'", "'nope'"]
    if case == "no manifest":
        write_group(env.root, "g", ["a", "ghost"])
        return profile(flash=[{"group": "g"}]), ["'p'", "'g'", "'ghost'"]
    if case == "excludes a non-member":
        return profile(flash=[{"group": "g", "exclude": ["zzz"]}]), ["'p'", "'g'", "'zzz'"]
    if case == "nested":
        write_group(env.root, "g", ["a", {"group": "g2"}])
        write_group(env.root, "g2", ["b"])
        return profile(flash=[{"group": "g"}]), ["'p'", "'g'", "g2"]
    if case == "init names an excluded member":
        prof = profile(flash=[{"group": "g", "exclude": ["b"]}])
        prof["init_flash"] = [{"path": "/bin/b.dap", "restart": "always"}]
        return prof, ["'b'", "'p'", "group 'g'"]
    raise AssertionError(case)


@pytest.mark.parametrize("case", ["unknown", "no manifest", "excludes a non-member",
                                  "nested", "init names an excluded member"])
def test_a_bad_group_use_is_refused_naming_profile_group_and_member(
        monkeypatch, tmp_path, capsys, case):
    prof, names = _error_case(monkeypatch, tmp_path, case)
    assert system.check_profile(prof) == 1
    out = capsys.readouterr().out
    for name in names:
        assert name in out, (name, out)


# --- AC7 ---------------------------------------------------------------------

def test_a_group_that_overflows_the_sysbin_is_refused_whole(monkeypatch, tmp_path, capsys):
    env = make_env(monkeypatch, tmp_path, elf_size=40 * 1024)
    prof = profile()
    monkeypatch.setattr(system, "parse_partition_sizes", lambda board: {"sysbin": 16 * BLOCK})
    assert system.check_profile_sysbin(prof) == 1
    out = capsys.readouterr().out
    assert "OVERFLOW" in out and "group 'g'" in out and "2 of 2 member(s)" in out
    staging = tmp_path / "staging"
    flashimg._stage(staging, BOARD, prof, no_init=True)
    assert (staging / "bin" / "a.dap").is_file() and (staging / "bin" / "b.dap").is_file()


def test_a_group_below_the_margin_names_the_shortfall_in_blocks(monkeypatch, tmp_path, capsys):
    make_env(monkeypatch, tmp_path, elf_size=8 * 1024)
    prof = profile()
    monkeypatch.setattr(system, "parse_partition_sizes", lambda board: {"sysbin": 4096 * BLOCK})
    assert system.check_profile_sysbin(prof) == 0
    out = capsys.readouterr().out
    used = int(re.search(r"(\d+)/4096 blocks", out).group(1))
    monkeypatch.setattr(system, "parse_partition_sizes",
                        lambda board: {"sysbin": (used + 1) * BLOCK})
    assert system.check_profile_sysbin(prof) == 1
    out = capsys.readouterr().out
    assert "1 block(s) free, below the" in out and "-block margin" in out
    assert "group 'g'" in out


def test_system_flash_refuses_a_group_that_does_not_fit_before_esptool(
        monkeypatch, tmp_path, capsys):
    env = make_env(monkeypatch, tmp_path, elf_size=40 * 1024)
    write_profile(env, profile())
    (env.root / ".duneos_board").write_text(BOARD + "\n")
    monkeypatch.setattr(cli, "DUNEOS_ROOT", env.root)
    monkeypatch.setattr(flashimg, "_get_sysbin_size", lambda board: 16 * BLOCK)
    monkeypatch.setattr(flashimg, "kernel_build_dir", lambda board: tmp_path / "out")

    def reached(*a, **k):
        raise AssertionError("esptool or the serial port was reached")
    monkeypatch.setattr(flashimg, "get_board_plugin", reached)
    monkeypatch.setattr(flashimg.serial_ports, "resolve", reached)
    monkeypatch.setattr(flashimg.board_reset, "ensure_flashable", reached)

    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "flash", "--profile", "p", "--no-build"])
    assert exc.value.code
    assert "does not fit" in str(exc.value.code) and "group:" in str(exc.value.code)
    assert "'g'" in str(exc.value.code)


# --- AC8 ---------------------------------------------------------------------

def _display_env(monkeypatch, tmp_path):
    return make_env(monkeypatch, tmp_path, board=NO_DISPLAY_BOARD,
                    caps={"b": {"capabilities": ["display"]}})


def test_a_group_member_the_board_cannot_run_is_skipped_with_one_line(
        monkeypatch, tmp_path, capsys):
    _display_env(monkeypatch, tmp_path)
    prof = profile(board=NO_DISPLAY_BOARD)
    assert system.check_profile(prof) == 0
    out = capsys.readouterr().out
    lines = [ln for ln in out.splitlines() if "skipped" in ln]
    assert len(lines) == 1
    assert "'b'" in lines[0] and "group 'g'" in lines[0] and "display" in lines[0]
    assert profile_groups.apps_flash(prof) == ["x", "a", "y"]

    staging = tmp_path / "staging"
    flashimg._stage(staging, NO_DISPLAY_BOARD, prof, no_init=True)
    assert (staging / "bin" / "a.dap").is_file()
    assert not (staging / "bin" / "b.dap").exists()


def test_build_and_size_print_the_skip_too(monkeypatch, tmp_path, capsys):
    _display_env(monkeypatch, tmp_path)
    prof = profile(board=NO_DISPLAY_BOARD)

    class Result:
        built = True
        skipped = False

    monkeypatch.setattr(builder, "build_single", lambda *a: Result())
    system.build_profile(prof, None, None, None, {}, None)
    assert "member 'b' skipped" in capsys.readouterr().out


def test_an_explicit_app_the_board_cannot_run_keeps_the_hard_error(
        monkeypatch, tmp_path, capsys):
    _display_env(monkeypatch, tmp_path)
    prof = profile(board=NO_DISPLAY_BOARD, flash=["b", {"group": "g"}])
    assert system.check_profile(prof) == 1
    assert "app 'b' cannot run on board" in capsys.readouterr().out


# --- AC9 ---------------------------------------------------------------------

def missing_bins(bins: list[str], group: dict) -> list[str]:
    covered = set(group["members"]) | set(group.get("excluded", {}))
    return sorted(b for b in bins if b not in covered)


def tracked_bins() -> list[str]:
    names = []
    for line in git("ls-files", "-s", "apps/system/bin/*/duneos.yaml").splitlines():
        meta, _path = line.split("\t")
        names.append(yaml.safe_load(git("cat-file", "blob", meta.split()[1]))["name"])
    return sorted(names)


def cli_core() -> dict:
    return yaml.safe_load(blob("profiles/groups/cli-core.yaml"))


def test_every_bin_is_in_cli_core_or_excluded_with_a_reason():
    group, bins = cli_core(), tracked_bins()
    assert bins, "no tracked bin found"
    assert missing_bins(bins, group) == [], (
        "bins in neither the cli-core group nor its `excluded:` list")
    for name, reason in group["excluded"].items():
        assert isinstance(reason, str) and reason.strip(), f"{name}: no reason"
    assert not set(group["members"]) & set(group["excluded"])
    assert set(group["members"]) <= set(bins), "a member that is not a bin"
    assert set(group["excluded"]) <= set(bins), "an exclusion that is not a bin"


def test_the_bin_check_names_a_bin_nobody_placed():
    group = {"members": ["ls"], "excluded": {"sh": "needs PSRAM"}}
    assert missing_bins(["ls", "sh", "newbin"], group) == ["newbin"]


# --- AC10 --------------------------------------------------------------------

def test_the_tracked_profiles_that_use_a_group_expand_to_every_required_bin():
    from dbt.tests.profile_index import tracked_profile
    for name in ("m5stack-core-default", "m5stack-core-led", "m5stack-core-netram",
                 "cardputer-release", "t-embed-release", "cardputer-full"):
        apps = set(tracked_profile(name)["apps_flash"])
        assert {c for c in system.PROCESS_TOOLS} <= apps, name


def _fixture_group(tmp_path, members, **item):
    write_group(tmp_path, "g", members)
    return {"group": "g", **item}


def _expanded(tmp_path, doc, members, exclude):
    entry = _fixture_group(tmp_path, members, **({"exclude": exclude} if exclude else {}))
    from dbt.tests.profile_index import expand_doc
    return expand_doc({**doc, "apps_flash": doc["apps_flash"] + [entry]}, tmp_path)


def test_a_group_that_withholds_a_process_tool_fails_the_process_tool_rule(tmp_path):
    from dbt.tests.test_process_tools import TOOLS
    members = sorted(TOOLS)
    doc = {"name": "p", "board": "m5stack-core", "apps_flash": ["usb_shell"]}
    assert system.process_tools_error(_expanded(tmp_path, doc, members, [])) is None
    assert system.process_tools_error(_expanded(tmp_path, doc, members, ["kill"])) is not None


def test_a_group_that_withholds_stop_fails_the_service_command_rule(tmp_path):
    from dbt.tests.test_profile_service_cmds import CONTROL_CMDS, SERVICE_CMDS
    members = sorted(SERVICE_CMDS | CONTROL_CMDS)
    doc = {"name": "p", "board": "m5stack-core", "apps_flash": []}

    def broken(exclude):
        apps = set(_expanded(tmp_path, doc, members, exclude)["apps_flash"])
        return bool(apps & SERVICE_CMDS) and not CONTROL_CMDS <= apps

    assert not broken([])
    assert broken(["stop"])


def test_a_group_that_withholds_sd_fails_the_sd_bin_rule(tmp_path):
    from dbt.tests.test_sd_bin_in_profiles import _missing_sd
    doc = {"name": "p", "board": "m5stack-cardputer", "apps_flash": ["usb_shell"]}
    assert _missing_sd({"p": _expanded(tmp_path, doc, ["sd", "ls"], [])}) == []
    assert _missing_sd({"p": _expanded(tmp_path, doc, ["sd", "ls"], ["sd"])}) == ["p"]


def test_a_group_that_withholds_a_bin_fails_the_full_profile_rule(tmp_path):
    bins = {"ls", "cp", "shot"}
    doc = {"name": "x-full", "board": "m5stack-cardputer", "apps_flash": []}

    def missing(exclude):
        shipped = set(_expanded(tmp_path, doc, sorted(bins), exclude)["apps_flash"])
        return sorted(bins - shipped)

    assert missing([]) == []
    assert missing(["cp"]) == ["cp"]


def test_a_group_that_withholds_a_command_fails_the_release_rule_but_not_an_exempt_one(tmp_path):
    from dbt.tests.test_release_profiles import FLASH_EXEMPT
    commands = {"ls", "edit"}
    doc = {"name": "t-embed-release", "board": "lilygo-t-embed-cc1101", "apps_flash": []}

    def missing(exclude):
        apps = set(_expanded(tmp_path, doc, sorted(commands), exclude)["apps_flash"])
        return commands - apps - FLASH_EXEMPT.get(doc["name"], set())

    assert missing([]) == set()
    assert missing(["edit"]) == set()
    assert missing(["ls"]) == {"ls"}


def test_a_group_that_withholds_a_tool_breaks_the_led_profile_relation(tmp_path):
    base = {"name": "d", "board": "m5stack-core", "apps_flash": []}
    default = _expanded(tmp_path, base, ["ps", "ls"], [])["apps_flash"]
    led = _expanded(tmp_path, {**base, "name": "l"}, ["ps", "ls"], ["ls"])["apps_flash"]
    assert default == ["ps", "ls"]
    assert led == ["ps"] and led != default


def test_the_tracked_expansion_applies_the_board_filter_and_flash_wins(tmp_path):
    from dbt.tests.profile_index import expand_doc
    write_group(tmp_path, "g", ["a", "b"])
    doc = {"name": "p", "board": "m5stack-core", "apps_flash": ["a"],
           "apps_sd": [{"group": "g"}, "c"]}
    out = expand_doc(doc, tmp_path)
    assert out["apps_flash"] == ["a"] and out["apps_sd"] == ["b", "c"]


# --- AC11 --------------------------------------------------------------------

def test_the_m5_default_ships_the_file_tools_through_the_group():
    from dbt.tests.profile_index import tracked_profile
    raw = yaml.safe_load(blob("profiles/m5stack-core-default/profile.yaml"))
    assert {"group": "cli-core"} in raw["apps_flash"]
    assert {"rm", "mkdir", "wc", "cp"} <= set(tracked_profile("m5stack-core-default")["apps_flash"])


def test_every_tracked_profile_that_names_a_group_names_a_tracked_group():
    names = {Path(p).stem for p in git("ls-files", "profiles/groups").split()}
    for line in git("ls-files", "profiles/*/profile.yaml").split():
        doc = yaml.safe_load(blob(line)) or {}
        for key in ("apps_flash", "apps_sd"):
            for item in doc.get(key) or []:
                if isinstance(item, dict):
                    assert item["group"] in names, (line, item)
    assert tracked_groups_root().is_dir()


# --- AC14 --------------------------------------------------------------------

def _editor(monkeypatch, tmp_path, raw_flash):
    env = make_env(monkeypatch, tmp_path)
    prof = profile(flash=raw_flash)
    write_profile(env, prof)
    import dbt.manifest as manifest
    monkeypatch.setattr(manifest, "load_manifest", lambda d: dict(env.manifests[d.name]))
    monkeypatch.setattr(tui, "find_apps", lambda: [(d, False) for d in env.dirs.values()])
    monkeypatch.setattr(tui, "DUNEOS_ROOT", env.root)
    screen = tui.ProfileEditorScreen("p")
    screen._load_apps()
    monkeypatch.setattr(screen, "_refresh", lambda: None)
    monkeypatch.setattr(screen, "_active_col", lambda: "flash")
    return screen


def test_the_tui_keeps_the_group_reference_and_the_exclusion_on_save(monkeypatch, tmp_path):
    raw = ["x", {"group": "g", "exclude": ["b"]}, "y"]
    screen = _editor(monkeypatch, tmp_path, raw)
    assert screen._group_of["flash"] == {"a": "g"}
    saved = screen._build_profile_dict()
    assert saved["apps_flash"] == raw
    assert "a" not in saved["apps_flash"]


def test_a_tui_edit_adds_an_app_without_flattening_the_group(monkeypatch, tmp_path):
    screen = _editor(monkeypatch, tmp_path, ["x", {"group": "g"}])
    screen._state["y"]["flash"] = (True, None, "")
    saved = screen._build_profile_dict()
    assert saved["apps_flash"] == ["x", {"group": "g"}, "y"]


def test_a_group_member_cannot_be_unstaged_in_the_tui(monkeypatch, tmp_path):
    screen = _editor(monkeypatch, tmp_path, ["x", {"group": "g"}])
    index = [n for n, _ in screen._apps].index("a")
    screen._cursor["flash"] = index
    for _ in range(4):
        screen.action_cycle_state()
        assert screen._state["a"]["flash"][0] is True
    assert screen._build_profile_dict()["apps_flash"] == ["x", {"group": "g"}]


def test_rebuild_list_drops_an_unstaged_explicit_name_and_keeps_references():
    raw = ["x", {"group": "g"}, "y"]
    assert profile_groups.rebuild_list(raw, ["x", "a", "b"], {"a", "b"}) == ["x", {"group": "g"}]


# --- AC13 (the script; the run itself is the owner's board run) ----------------

def test_the_m5_board_script_runs_only_programs_the_image_carries(tmp_path):
    from dbt import shell
    from dbt.tests.profile_index import tracked_profile

    copy = tmp_path / "profile-groups-m5.yaml"
    copy.write_text(blob("tests/board/profile-groups-m5.yaml"), encoding="utf-8")
    steps = shell.parse_script(copy)
    commands = [s["command"] for s in steps if s["kind"] == "run"]
    assert commands[:5] == ["mkdir /tmp/pg", "cp /init.yaml /tmp/pg/i", "wc /tmp/pg/i",
                            "rm /tmp/pg/i", "cat /tmp/pg/i"]
    assert [s["command"] for s in steps if s["kind"] == "run" and s.get("status", 0) != 0] == ["cat /tmp/pg/i"]
    image = set(tracked_profile("m5stack-core-default")["apps_flash"])
    assert {c.split()[0] for c in commands} <= image
    assert [s for s in steps if s["kind"] == "klog"][0]["alerts"] == "none"
