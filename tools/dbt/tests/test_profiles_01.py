"""Images made of three groups, board scripts that list their commands, flash that no longer blocks.

Tracked profiles, groups, boards, manifests and scripts are read from the git index; every planted
case is built under tmp_path.
"""

import copy
import importlib.util
import re
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, cli, flashimg, profile_groups, shell, system  # noqa: E402
from dbt.tests.profile_index import (_tracked_manifests, tracked_groups_root,  # noqa: E402
                                     tracked_profile)
from dbt.tests.shell_fakes import Reply  # noqa: E402
from dbt.tests.test_assets_sd import _tree_of_small_files  # noqa: E402
from dbt.tests.test_profile_groups import (BLOCK, BOARD, NO_DISPLAY_BOARD, blob, git,  # noqa: E402
                                           make_env, profile, tracked_bins, write_group,
                                           write_profile)
from dbt.tests.test_profile_groups_02 import tracked_raw_profiles  # noqa: E402
from dbt.tests.test_shell_script import _check, _go, _write  # noqa: E402

GROUPS = ("base", "diagnostics", "network")


def tracked_groups() -> dict[str, dict]:
    root = tracked_groups_root()
    return {n: profile_groups.read_group(root, n) for n in profile_groups.group_names(root)}


# --- the groups ------------------------------------------------------------------

def test_the_groups_directory_holds_exactly_the_three_groups():
    assert sorted(Path(p).name for p in git("ls-files", "profiles/groups").split()) == [
        f"{n}.yaml" for n in GROUPS]
    groups = tracked_groups()
    assert sorted(groups) == list(GROUPS)
    assert groups["base"]["when"]["sh"] == ["psram"]
    assert "ping" in groups["network"]["when"] and "shot" in groups["diagnostics"]["when"]


def group_problems(groups: dict[str, dict], bins: list[str], manifests: dict[str, dict]) -> list[str]:
    """What is wrong with how `groups` place `bins`, given each bin's manifest."""
    places: dict[str, list[str]] = {}
    out = []
    for gname, group in groups.items():
        for app in group["members"]:
            places.setdefault(app, []).append(f"{gname} members")
            if manifests.get(app, {}).get("capabilities"):
                out.append(f"{app}: a member of {gname} declares capabilities, put it under when")
        for app, caps in group["when"].items():
            places.setdefault(app, []).append(f"{gname} when")
            declared = manifests.get(app, {}).get("capabilities") or []
            if sorted(caps) != sorted(declared):
                out.append(f"{app}: when says {caps}, the manifest says {declared}")
        for app, reason in group["excluded"].items():
            places.setdefault(app, []).append(f"{gname} excluded")
            if not reason.strip():
                out.append(f"{app}: no reason")
    out += [f"{b}: in no group" for b in bins if b not in places]
    out += [f"{a}: in {w}" for a, w in places.items() if len(w) > 1]
    out += [f"{a}: not a bin" for a in places if a not in bins]
    return out


def test_every_bin_is_in_exactly_one_group_and_every_when_equals_its_manifest():
    assert group_problems(tracked_groups(), tracked_bins(), _tracked_manifests()) == []


def test_a_planted_mismatch_or_a_misplaced_bin_fails_the_check():
    groups = copy.deepcopy(tracked_groups())
    bins, manifests = tracked_bins(), _tracked_manifests()
    groups["network"]["when"]["iw"] = ["net"]
    assert any(p.startswith("iw: when says") for p in group_problems(groups, bins, manifests))
    groups = copy.deepcopy(tracked_groups())
    groups["diagnostics"]["members"].append("ls")
    assert "ls: in ['base members', 'diagnostics members']" in group_problems(groups, bins, manifests)
    groups = copy.deepcopy(tracked_groups())
    del groups["base"]["when"]["sh"]
    assert "sh: in no group" in group_problems(groups, bins, manifests)


# --- a planted group, one `when:` command ------------------------------------------

def _planted(monkeypatch, tmp_path, members, when, caps=None):
    env = make_env(monkeypatch, tmp_path, caps=caps or {"b": {"capabilities": ["screen"]}},
                   groups={})
    write_group(env.root, "g", members, when=when)
    profile_groups._MEMO.clear()
    return env


def test_a_when_command_the_board_lacks_is_absent_and_prints_nothing(monkeypatch, tmp_path, capsys):
    _planted(monkeypatch, tmp_path, ["a"], {"b": ["screen"]})
    plain = profile(board=NO_DISPLAY_BOARD, flash=[{"group": "g"}])
    assert profile_groups.apps_flash(plain) == ["a"]
    assert system.check_profile(plain) == 0
    out = capsys.readouterr().out
    assert "'b'" not in out and "skipped" not in out
    assert profile_groups.apps_flash(profile(flash=[{"group": "g"}])) == ["a", "b"]


def test_a_member_the_board_cannot_run_makes_the_check_fail_naming_group_command_capability(
        monkeypatch, tmp_path, capsys):
    env = _planted(monkeypatch, tmp_path, ["a", "b"], {})
    prof = profile(board=NO_DISPLAY_BOARD, flash=[{"group": "g"}])
    write_profile(env, prof)
    assert system.check_profile(prof) == 1
    out = capsys.readouterr().out
    assert "group 'g'" in out and "member 'b'" in out and "screen" in out
    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "check", "--profile", "p"])
    assert exc.value.code not in (0, None)


def test_exclude_accepts_a_when_command(monkeypatch, tmp_path):
    _planted(monkeypatch, tmp_path, ["a"], {"b": ["screen"]})
    prof = profile(flash=[{"group": "g", "exclude": ["b"]}])
    assert profile_groups.apps_flash(prof) == ["a"]
    assert system.check_profile(prof) == 0


@pytest.mark.parametrize("text, field", [
    ("name: g\nmembers: [a]\nwhen: [b]\n", "when"),
    ("name: g\nmembers: [a]\nwhen: {b: display}\n", "when"),
    ("name: g\nmembers: [a]\nwhen: {b: []}\n", "when"),
    ("name: g\nmembers: [a]\nwhen: {a: [display]}\n", "when"),
    ("name: g\nmembers: [a]\nexcluded: {a: why}\n", "excluded"),
])
def test_a_malformed_when_is_refused_naming_the_field(monkeypatch, tmp_path, text, field):
    env = make_env(monkeypatch, tmp_path, groups={})
    path = env.root / "profiles" / "groups" / "g.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    with pytest.raises(SystemExit) as exc:
        profile_groups.read_group(env.root, "g")
    assert f"field '{field}'" in str(exc.value)


# --- the tracked profiles --------------------------------------------------------

COUNTS = {
    "cardputer-default": (57, 4), "cardputer-full": (65, 27), "cardputer-release": (63, 0),
    "cardputer-net": (58, 0), "t-embed-default": (53, 6), "t-embed-full": (68, 28),
    "t-embed-gfx": (67, 5), "t-embed-release": (66, 0),
    "guition-jc4880p443c-default": (69, 0), "kincony-a16-default": (48, 0),
    "lilygo-t-watch-2020-v1-default": (69, 0), "m5stack-core-default": (72, 0),
    "m5stack-core-led": (75, 0), "m5stack-core-netram": (74, 0),
    "waveshare-rp2350-lcd-147-default": (42, 0), "waveshare-rp2350-lcd-147-bench": (47, 0),
    "waveshare-rp2350-touch-lcd-28-default": (49, 0),
}
NETWORK_COMMANDS = {"ifconfig", "route", "ifup", "ifdown", "wget", "hostapd_cli"}


@pytest.mark.parametrize("name, counts", sorted(COUNTS.items()))
def test_a_tracked_profile_expands_to_the_counts_of_the_table(name, counts):
    prof = tracked_profile(name)
    assert (len(prof["apps_flash"]), len(prof["apps_sd"])) == counts


def test_the_gains_and_losses_of_the_table():
    full = set(tracked_profile("cardputer-full")["apps_flash"])
    assert {"iw", "wpa_cli", "ping", "evtest", "gpioinfo", "gpioget", "gpioset", "i2cdetect",
            "i2cget", "i2cset", "i2ctransfer", "i2c_watch", "du", "shot", "edit"} <= full
    release = set(tracked_profile("cardputer-release")["apps_flash"])
    assert {"shot", "edit", "gpioinfo", "i2cget", "i2cset", "i2c_watch", "hostapd_cli", "ifup",
            "ifdown", "wget"} <= release
    net = set(tracked_profile("cardputer-net")["apps_flash"])
    assert not {"edit", "shot"} & net and "ping" in net
    for name in ("waveshare-rp2350-lcd-147-default", "waveshare-rp2350-lcd-147-bench",
                 "waveshare-rp2350-touch-lcd-28-default"):
        assert not NETWORK_COMMANDS & set(tracked_profile(name)["apps_flash"]), name


def _board_of(profile_name: str) -> dict:
    return yaml.safe_load(blob(f"boards/{tracked_profile(profile_name)['board']}/board.yaml"))


def _group_names(doc: dict) -> list[str]:
    return [i["group"] for i in doc.get("apps_flash") or [] if isinstance(i, dict)]


def _shell_profiles() -> dict[str, dict]:
    return {n: d for n, (d, _t) in tracked_raw_profiles().items()
            if not n.endswith("-recovery")
            and any(s in (d.get("apps_flash") or []) for s in system.SYSTEM_SHELLS)}


def test_every_profile_with_a_shell_names_the_groups_its_board_gets():
    shells = _shell_profiles()
    assert len(shells) >= 15
    for name, doc in shells.items():
        names = _group_names(doc)
        has_net = capabilities.unavailable(["net"], _board_of(name)) is None
        assert "base" in names and "diagnostics" in names, name
        assert ("network" in names) is has_net, name


def test_only_cardputer_net_excludes_anything():
    for name, (doc, _t) in tracked_raw_profiles().items():
        has_exclude = any(isinstance(i, dict) and "exclude" in i
                          for k in profile_groups.LIST_KEYS for i in doc.get(k) or [])
        assert has_exclude is (name == "cardputer-net"), name


def test_sh_is_on_a_psram_board_with_a_shell_and_nowhere_else():
    seen_psram = 0
    for name in COUNTS:
        prof = tracked_profile(name)
        has_psram = capabilities.board_has_psram(_board_of(name))
        in_image = "sh" in prof["apps_flash"] + prof["apps_sd"]
        assert in_image is has_psram, name
        seen_psram += has_psram
    assert seen_psram >= 5
    for name in ("cardputer-default", "cardputer-full", "kincony-a16-default",
                 "m5stack-core-default", "waveshare-rp2350-lcd-147-default"):
        assert "sh" not in tracked_profile(name)["apps_flash"], name
    for name in ("t-embed-default", "t-embed-full", "t-embed-release", "t-embed-gfx",
                 "guition-jc4880p443c-default"):
        assert "sh" in tracked_profile(name)["apps_flash"], name


# --- `needs:` in a board script ----------------------------------------------------

def test_a_needs_list_parses():
    path = _scratch("needs: [ping, sha256sum, mkfs.vfat]\nsteps:\n  - kind: sleep\n    seconds: 1\n")
    needs, steps = shell.read_script(path)
    assert needs == ["ping", "sha256sum", "mkfs.vfat"] and len(steps) == 1
    assert shell.parse_script(path) == steps


_SCRATCH: list[Path] = []


def _scratch(text: str) -> Path:
    import tempfile
    if not _SCRATCH:
        _SCRATCH.append(Path(tempfile.mkdtemp(prefix="dbt-needs-")))
    path = _SCRATCH[0] / f"s{len(list(_SCRATCH[0].iterdir()))}.yaml"
    path.write_text(text)
    return path


STEP = "steps:\n  - kind: sleep\n    seconds: 1\n"


@pytest.mark.parametrize("needs", ["sh", "[ping, '']", "[ping, ping]", "['a b']", "['a/b']",
                                   "[3]", "{a: b}"])
def test_a_bad_needs_is_refused_and_check_opens_no_port(tmp_path, capsys, needs):
    code, err = _check(capsys, _write(tmp_path, f"needs: {needs}\n{STEP}"))
    assert code == 125 and "needs" in err


def test_check_accepts_a_needs_without_a_port(tmp_path, capsys):
    code, err = _check(capsys, _write(tmp_path, f"needs: [ping]\n{STEP}"))
    assert code == 0, err


def _recording_board(present: set[str]):
    seen: list[str] = []

    def handler(cmd):
        seen.append(cmd)
        assert not cmd.startswith("ls"), "the lookup uses built-ins only"
        if cmd.startswith("test -e "):
            paths = re.findall(r"test -e (\S+)", cmd)
            return Reply("", 0 if any(p in present for p in paths) else 1)
        return Reply("")
    return handler, seen


RUN = "steps:\n  - kind: run\n    command: echo hi\n"


def test_a_missing_command_ends_the_run_with_125_before_any_step(monkeypatch, tmp_path, capsys):
    handler, seen = _recording_board({"/bin/ls.dap"})
    code, out, err, board = _go(monkeypatch, tmp_path, capsys,
                                f"needs: [ping, iw]\n{RUN}", handler)
    assert code == 125
    assert "s.yaml" in err and "ping, iw" in err
    assert "echo hi" not in " ".join(seen) and "passed" not in out


def test_a_command_found_only_on_the_sd_is_accepted(monkeypatch, tmp_path, capsys):
    handler, seen = _recording_board({"/sd/bin/ping.dap", "/sd/apps/iw.dap"})
    code, out, err, _b = _go(monkeypatch, tmp_path, capsys, f"needs: [ping, iw]\n{RUN}", handler)
    assert code == 0 and "1 passed" in out
    assert "echo hi" in seen


def test_a_lookup_that_does_not_finish_is_not_a_missing_command(monkeypatch, tmp_path, capsys):
    def handler(cmd):
        return Reply(hang=True) if cmd.startswith("test -e ") else Reply("")
    code, out, err, _b = _go(monkeypatch, tmp_path, capsys, f"needs: [ping]\n{RUN}", handler)
    assert code == 125 and "did not finish" in err and "which this board" not in err
    assert "passed" not in out


def test_a_script_without_needs_looks_for_nothing(monkeypatch, tmp_path, capsys):
    handler, seen = _recording_board(set())
    code, out, _err, _b = _go(monkeypatch, tmp_path, capsys, RUN, handler)
    assert code == 0 and not [c for c in seen if c.startswith("test -e")]


# --- every command a script uses is in its needs --------------------------------

def _tracked_scripts() -> list[str]:
    return git("ls-files", "tests/board/*.yaml").split()


_HEAD_WORDS = {"if", "then", "elif", "else", "do", "while", "until", "!", "time", "{", "}", "fi",
               "done", "esac"}
_SHELLS = {"sh", "bash", "ash"}


def _group_end(text: str, i: int) -> int:
    """Index of the `)` that closes the `$(` whose body starts at `i`."""
    depth = 1
    while i < len(text):
        depth += text[i] == "("
        depth -= text[i] == ")"
        if depth == 0:
            return i
        i += 1
    return len(text)


def _expansion(text: str, i: int) -> tuple[set[str], int]:
    """The commands of the `$(...)` at `i` (none for `$((...))`) and the index after it."""
    end = _group_end(text, i + 2)
    if text.startswith("$((", i):
        return set(), end + 1
    return used_commands(text[i + 2:end]), end + 1


def used_commands(text: str) -> set[str]:
    """The command word of each simple command of a shell line, inside `$( )`, backticks,
    `( )`, `{ }`, `sh -c '...'` and after if / while / until / !, never an argument."""
    found: set[str] = set()
    i, n = 0, len(text)
    at_start, skip_to_sep, payload, cmd = True, False, False, None
    while i < n:
        c = text[i]
        if c in ";\n|&()":
            at_start, skip_to_sep, cmd = True, False, None
            i += 1
            continue
        if c.isspace():
            i += 1
            continue
        word, quoted = "", ""
        while i < n and not text[i].isspace() and text[i] not in ";|&()\n":
            ch = text[i]
            if ch == "'":
                end = text.find("'", i + 1)
                end = n if end < 0 else end
                word += text[i + 1:end]
                quoted = text[i + 1:end]
                i = end + 1
            elif ch == '"':
                j = i + 1
                while j < n and text[j] != '"':
                    if text.startswith("$(", j):
                        more, j = _expansion(text, j)
                        found |= more
                    else:
                        j += 1
                word += text[i + 1:j]
                quoted = text[i + 1:j]
                i = j + 1
            elif ch == "`":
                end = text.find("`", i + 1)
                end = n if end < 0 else end
                found |= used_commands(text[i + 1:end])
                i = end + 1
            elif text.startswith("$(", i):
                more, i = _expansion(text, i)
                found |= more
            else:
                word += ch
                i += 1
        if payload:
            found |= used_commands(quoted or word)
            payload = False
        elif cmd in _SHELLS and word == "-c":
            payload = True
        elif at_start and not skip_to_sep:
            if word in ("for", "case"):
                at_start, skip_to_sep = False, True
            elif not (word in _HEAD_WORDS or re.match(r"^\w+=", word)
                      or re.match(r"^\d*[<>]", word)):
                if word and word[0] != "$":
                    cmd = word.rsplit("/", 1)[-1]
                    found.add(cmd)
                at_start = False
    return found


def undeclared(path: Path, bins: set[str], base: set[str]) -> list[str]:
    needs, steps = shell.read_script(path)
    from dbt.tests.test_board_script_commands import _runs
    used: set[str] = set()
    for step in _runs(steps):
        looks = step.get("expect") or step.get("expect_not")
        if step.get("status") == 127 or (step.get("status") == "any" and not looks):
            continue
        used |= used_commands(step["command"])
    return sorted((used & bins) - base - set(needs))


def _bins_and_base() -> tuple[set[str], set[str]]:
    return set(tracked_bins()), set(tracked_groups()["base"]["members"])


def test_every_tracked_script_lists_the_commands_not_every_board_has(tmp_path):
    bins, base = _bins_and_base()
    bad = {}
    for name in _tracked_scripts():
        copy_ = tmp_path / Path(name).name
        copy_.write_text(blob(name), encoding="utf-8")
        left = undeclared(copy_, bins, base)
        if left:
            bad[name] = left
    assert bad == {}


@pytest.mark.parametrize("command", [
    "sh -c 'ping x'", "n=$(ping x)", 'test "$(ping x)" = b', "if ! ping x; then echo a; fi",
    "{ ping x; }", "(ping x)", "until ping x; do echo a; done", "/bin/ping x",
    "echo a | ping x", "for i in 1 2; do ping x; done", "echo `ping x`",
])
def test_the_scanner_finds_a_command_in_every_shell_form(tmp_path, command):
    bins, base = _bins_and_base()
    assert "ping" in used_commands(command)
    text = "steps:\n  - kind: run\n    command: " + yaml.safe_dump(command).strip().removesuffix("...").strip() + "\n"
    assert "ping" in undeclared(_write(tmp_path, text, "p.yaml"), bins, base)


@pytest.mark.parametrize("command", [
    "echo ping", "wpa_cli ping", "echo 'ping x'", 'echo "ping x"', "ls ping", "n=$((n + 1))",
    "cat /tmp/ping", "echo x > /tmp/ping", "for i in ping; do echo $i; done",
])
def test_the_scanner_does_not_take_a_word_for_a_command(command):
    assert "ping" not in used_commands(command)


def test_a_status_any_step_with_an_expect_must_declare_its_commands(tmp_path):
    bins, base = _bins_and_base()
    run = "steps:\n  - kind: run\n    command: ping x\n    status: any\n"
    assert undeclared(_write(tmp_path, run, "a.yaml"), bins, base) == []
    expect = run + "    expect:\n      - ok\n"
    assert undeclared(_write(tmp_path, expect, "b.yaml"), bins, base) == ["ping"]


def test_a_planted_script_that_forgets_a_command_fails_the_rule(tmp_path):
    bins, base = _bins_and_base()
    run = "steps:\n  - kind: run\n    command: ls | ping -c 1 x\n"
    assert undeclared(_write(tmp_path, run, "a.yaml"), bins, base) == ["ping"]
    assert undeclared(_write(tmp_path, "needs: [ping]\n" + run, "b.yaml"), bins, base) == []
    free = run + "    status: any\n"
    assert undeclared(_write(tmp_path, free, "c.yaml"), bins, base) == []
    gone = run + "    status: 127\n"
    assert undeclared(_write(tmp_path, gone, "d.yaml"), bins, base) == []


# --- the size check ---------------------------------------------------------------

def test_an_image_below_the_margin_warns_with_the_free_blocks_and_passes(tmp_path, capsys):
    capacity = 32 * BLOCK
    margin = system.margin_blocks(32)
    n = 0
    while True:
        tree = _tree_of_small_files(tmp_path / f"t{n}", n)
        usage = flashimg.pack_usage(tree, capacity)
        assert usage is not None, "never reached the margin band"
        if 32 - usage[0] < margin:
            break
        n += 1
    assert system.check_sysbin_fit(tree, capacity) == 0
    out = capsys.readouterr().out
    assert f"{32 - usage[0]} block(s) free" in out and f"{margin}-block margin" in out
    assert "OVERFLOW" not in out


def test_an_unbuilt_app_still_fails_the_size_check(monkeypatch, tmp_path, capsys):
    env = make_env(monkeypatch, tmp_path)
    monkeypatch.setattr(system, "parse_partition_sizes", lambda board: {"sysbin": 4096 * BLOCK})
    (env.dirs["a"] / "build" / "app.elf").unlink()
    assert system.check_profile_sysbin(profile()) == 1
    assert "unbuilt app" in capsys.readouterr().out


KIB = 1024


def _flash_room(monkeypatch, tmp_path, capacity_kb, flash_mb=8, declared=None):
    root = tmp_path / "root"
    board = root / "boards" / "b"
    board.mkdir(parents=True)
    text = f"board:\n  name: b\n  flash_size_mb: {flash_mb}\n"
    if declared:
        text += f"  sysbin_size_kb: {declared}\n"
    (board / "board.yaml").write_text(text)
    (board / "partitions.csv").write_text(
        f"sysbin, data, spiffs, 0x190000, 0x{capacity_kb * KIB:x}\n")
    monkeypatch.setattr(flashimg, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "DUNEOS_ROOT", root)
    staging = tmp_path / "staging"
    staging.mkdir()
    return staging


def _fill(staging: Path, kib: int):
    for i in range(kib // 256):
        (staging / f"f{i}.bin").write_bytes(bytes([i % 251 + 1]) * (256 * KIB))


def test_a_no_fit_message_gives_the_value_that_makes_the_image_fit(monkeypatch, tmp_path):
    staging = _flash_room(monkeypatch, tmp_path, 1024)
    _fill(staging, 1792)
    msg = flashimg.no_fit_message("b", "p", staging, 1024 * KIB)
    assert "the image needs " in msg and "the sysbin partition of b has 1024 KiB" in msg
    assert "flash left: 4544 KiB (1 MiB stays for /data)" in msg
    assert "/data is lost, save it first" in msg
    value = int(re.search(r"sysbin_size_kb: (\d+)", msg).group(1))
    assert value % 1024 == 0 and value > 1024
    used, total = flashimg.pack_usage(staging, value * KIB)
    assert total - used >= system.margin_blocks(total)


def test_a_no_fit_message_says_so_when_no_accepted_value_is_enough(monkeypatch, tmp_path):
    staging = _flash_room(monkeypatch, tmp_path, 1024, flash_mb=4)
    _fill(staging, 3072)
    msg = flashimg.no_fit_message("b", "p", staging, 1024 * KIB)
    assert "flash left: 448 KiB" in msg
    assert "no `sysbin_size_kb` the generator accepts is enough" in msg
    assert "set `sysbin_size_kb" not in msg


@pytest.mark.parametrize("board, capacity_kb, image_kb, limit_kb", [
    ("kincony-A16", 1024, 1280, 1472),
    ("m5stack-cardputer", 3072, 4800, 5568),
])
def test_an_image_that_fits_only_at_a_limit_that_is_not_a_whole_mib_gets_the_limit(
        monkeypatch, tmp_path, board, capacity_kb, image_kb, limit_kb):
    flash_mb = _tracked_board(board)["flash_size_mb"]
    staging = _flash_room(monkeypatch, tmp_path, capacity_kb, flash_mb=flash_mb)
    _fill(staging, image_kb)
    assert flashimg.sysbin_kb_limit("b") == limit_kb
    msg = flashimg.no_fit_message("b", "p", staging, capacity_kb * KIB)
    assert f"set `sysbin_size_kb: {limit_kb}`" in msg
    assert "is enough" not in msg
    assert flashimg.pack_usage(staging, limit_kb * KIB) is not None


@pytest.mark.parametrize("board, capacity_kb, raw_kb, limit_kb", [
    ("kincony-A16", 1472, 1460, 1472),
    ("kincony-A16", 1024, 1450, 1472),
    ("m5stack-cardputer", 3072, 5550, 5568),
])
def test_a_figure_counts_the_filesystem_blocks_when_the_raw_bytes_fit_the_limit(
        monkeypatch, tmp_path, board, capacity_kb, raw_kb, limit_kb):
    flash_mb = _tracked_board(board)["flash_size_mb"]
    staging = _flash_room(monkeypatch, tmp_path, capacity_kb, flash_mb=flash_mb)
    for i in range(raw_kb // 50):
        (staging / f"f{i}.bin").write_bytes(bytes([i % 251 + 1]) * (50 * KIB))
    assert flashimg.sysbin_kb_limit("b") == limit_kb
    assert flashimg.pack_usage(staging, limit_kb * KIB) is None
    msg = flashimg.no_fit_message("b", "p", staging, capacity_kb * KIB)
    needed = int(re.search(r"the image needs (\d+) KiB", msg).group(1))
    assert needed > limit_kb >= capacity_kb
    assert "no `sysbin_size_kb` the generator accepts is enough" in msg


def test_a_declared_larger_value_says_to_regenerate(monkeypatch, tmp_path):
    staging = _flash_room(monkeypatch, tmp_path, 1024, declared=3072)
    _fill(staging, 1792)
    msg = flashimg.no_fit_message("b", "p", staging, 1024 * KIB)
    assert "duneos-bspgen.py" in msg and "set `sysbin_size_kb" not in msg


def test_size_and_flash_refuse_an_image_that_does_not_fit_before_any_port(
        monkeypatch, tmp_path, capsys):
    env = make_env(monkeypatch, tmp_path, elf_size=40 * 1024)
    board = env.root / "boards" / BOARD
    (board / "board.yaml").write_text(
        (board / "board.yaml").read_text() + "  flash_size_mb: 8\n")
    (board / "partitions.csv").write_text(
        f"sysbin, data, spiffs, 0x190000, 0x{16 * BLOCK:x}\n")
    write_profile(env, profile())
    (env.root / ".duneos_board").write_text(BOARD + "\n")
    monkeypatch.setattr(cli, "DUNEOS_ROOT", env.root)
    monkeypatch.setattr(flashimg, "kernel_build_dir", lambda board: tmp_path / "out")
    monkeypatch.setattr(system, "compute_image_sizes", lambda p: {
        "kernel_size": 0, "kernel_max": 0, "per_app_flash": [], "per_app_sd": [],
        "sd_total": 0, "flash_max": 0, "flash_total": 0})

    def reached(*a, **k):
        raise AssertionError("esptool or the serial port was reached")
    monkeypatch.setattr(flashimg, "get_board_plugin", reached)
    monkeypatch.setattr(flashimg.serial_ports, "resolve", reached)
    monkeypatch.setattr(flashimg.board_reset, "ensure_flashable", reached)

    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "size", "--profile", "p"])
    out = capsys.readouterr().out
    assert exc.value.code == 1
    assert "the image needs" in out and "sysbin_size_kb: " in out and "flash left" in out

    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "flash", "--profile", "p", "--no-build"])
    message = str(exc.value.code)
    assert "the image needs" in message and "sysbin_size_kb: " in message
    assert "flash left" in message


# --- the CardPuter's partition table ------------------------------------------------

def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_profiles", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _tracked_board(name: str) -> dict:
    return yaml.safe_load(blob(f"boards/{name}/board.yaml"))["board"]


def test_the_cardputer_gets_a_three_mib_sysbin_and_the_kincony_keeps_one():
    gen = _bspgen()
    table = gen.generate_partitions(_tracked_board("m5stack-cardputer"))
    assert "sysbin,   data, spiffs,   0x190000,  0x300000" in table
    assert "userdata, data, spiffs,   0x490000,  0x370000" in table
    kincony = gen.generate_partitions(_tracked_board("kincony-A16"))
    assert "sysbin,   data, spiffs,   0x190000,  0x100000" in kincony
    assert "userdata, data, spiffs,   0x290000,  0x170000" in kincony
