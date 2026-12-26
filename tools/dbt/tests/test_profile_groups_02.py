"""Every profile that ships a shell takes its commands from the group.

Tracked profiles, groups, boards and manifests are read from the git index (LEG-38); every
planted case is built under tmp_path.
"""

import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, profile_groups, system  # noqa: E402
from dbt.tests.profile_index import (_tracked_manifests, _unusable_for,  # noqa: E402
                                     expand_doc, tracked_groups_root, tracked_profile)
from dbt.tests.test_profile_groups import blob, git, write_group  # noqa: E402

RECOVERY_NOTE = "minimal on purpose"


def tracked_raw_profiles() -> dict[str, tuple[dict, str]]:
    out = {}
    for path in git("ls-files", "profiles/*/profile.yaml").split():
        text = blob(path)
        doc = yaml.safe_load(text) or {}
        out[doc["name"]] = (doc, text)
    return out


def hand_named_members(docs: dict[str, dict], members: set[str]) -> dict[str, list[str]]:
    """Per profile, the group members written by name in apps_flash or apps_sd. A
    `*-recovery` profile is minimal on purpose and names its few commands."""
    found = {}
    for name, doc in sorted(docs.items()):
        if name.endswith("-recovery"):
            continue
        named = [item for key in profile_groups.LIST_KEYS for item in doc.get(key) or []
                 if isinstance(item, str) and item in members]
        if named:
            found[name] = named
    return found


def shell_without_group(docs: dict[str, dict]) -> list[str]:
    """Profiles that start a shell and name no group (the recovery images excepted)."""
    out = []
    for name, doc in sorted(docs.items()):
        if name.endswith("-recovery"):
            continue
        flash = doc.get("apps_flash") or []
        uses_group = any(isinstance(i, dict) for k in profile_groups.LIST_KEYS
                         for i in doc.get(k) or [])
        if any(s in flash for s in system.SYSTEM_SHELLS) and not uses_group:
            out.append(name)
    return out


def tracked_members() -> set[str]:
    members: set[str] = set()
    root = tracked_groups_root()
    for name in profile_groups.group_names(root):
        members |= {m for m in profile_groups.read_group(root, name)["members"]
                    if isinstance(m, str)}
    return members


# --- the gate: a member is never named by hand ---------------------------------

def test_no_tracked_profile_names_a_group_member_by_hand():
    docs = {n: d for n, (d, _t) in tracked_raw_profiles().items()}
    assert hand_named_members(docs, tracked_members()) == {}


def test_every_tracked_profile_that_ships_a_shell_names_the_group():
    docs = {n: d for n, (d, _t) in tracked_raw_profiles().items()}
    assert shell_without_group(docs) == []


def test_a_recovery_profile_says_why_it_names_its_commands():
    recoveries = {n: t for n, (_d, t) in tracked_raw_profiles().items()
                  if n.endswith("-recovery")}
    assert set(recoveries) == {"cardputer-recovery", "t-embed-recovery"}
    for name, text in recoveries.items():
        assert RECOVERY_NOTE in text.lower(), name


def test_the_gate_goes_red_on_a_planted_profile(tmp_path):
    write_group(tmp_path, "g", ["ls", "sh"])
    members = {m for m in profile_groups.read_group(tmp_path, "g")["members"]}
    planted = {
        "p": {"name": "p", "board": "b", "apps_flash": ["usb_shell", {"group": "g"}, "ls"]},
        "q": {"name": "q", "board": "b", "apps_flash": ["usb_shell", "sh"]},
        "q-recovery": {"name": "q-recovery", "board": "b", "apps_flash": ["usb_shell", "ls"]},
        "ok": {"name": "ok", "board": "b", "apps_flash": ["usb_shell", {"group": "g"}]},
    }
    assert hand_named_members(planted, members) == {"p": ["ls"], "q": ["sh"]}
    assert shell_without_group(planted) == ["q"]
    assert hand_named_members({"ok": planted["ok"]}, members) == {}
    assert shell_without_group({"ok": planted["ok"]}) == []


# --- the shell finds its interpreter -------------------------------------------

PSRAM_BOARD = {"board": {"name": "b", "psram_size_mb": 8}}
PLAIN_BOARD = {"board": {"name": "b", "psram_size_mb": 0}}


def _shell_profile(*apps):
    return {"name": "p", "board": "b", "apps_flash": ["usb_shell", *apps], "apps_sd": []}


def test_a_shell_without_sh_on_a_psram_board_is_refused():
    why = system.shell_interpreter_error(_shell_profile("ls"), PSRAM_BOARD)
    assert why is not None and "add `sh`" in why and "'p'" in why


def test_sh_in_apps_flash_satisfies_the_rule():
    assert system.shell_interpreter_error(_shell_profile("ls", "sh"), PSRAM_BOARD) is None


def test_a_board_without_psram_needs_no_sh():
    assert system.shell_interpreter_error(_shell_profile("ls"), PLAIN_BOARD) is None


def test_an_image_without_a_shell_needs_no_sh():
    prof = {"name": "p", "board": "b", "apps_flash": ["ls"], "apps_sd": []}
    assert system.shell_interpreter_error(prof, PSRAM_BOARD) is None


def test_sh_on_the_sd_does_not_satisfy_the_rule():
    prof = {**_shell_profile("ls"), "apps_sd": ["sh"]}
    assert system.shell_interpreter_error(prof, PSRAM_BOARD) is not None


def _board_of(name: str) -> dict:
    return yaml.safe_load(blob(f"boards/{name}/board.yaml")) or {}


def test_every_tracked_profile_that_ships_a_shell_can_run_a_compound_line():
    checked = 0
    for name, (doc, _t) in tracked_raw_profiles().items():
        prof = tracked_profile(name)
        assert system.shell_interpreter_error(prof, _board_of(prof["board"])) is None, name
        checked += any(s in prof["apps_flash"] for s in system.SYSTEM_SHELLS)
    assert checked >= 9


# --- AC2: what the group puts on each board ------------------------------------

def _expansion(profile_name: str):
    doc = tracked_raw_profiles()[profile_name][0]
    unusable = _unusable_for(doc["board"])
    root = tracked_groups_root()
    return profile_groups.expand_list(doc["apps_flash"], root, profile_name, "apps_flash",
                                      unusable)


def test_the_guition_default_carries_what_a_script_needs():
    apps = set(tracked_profile("guition-jc4880p443c-default")["apps_flash"])
    assert {"sh", "grep", "sed", "head", "tail", "find", "sleep", "cat", "ps"} <= apps


@pytest.mark.parametrize("profile", ["cardputer-default", "m5stack-core-default"])
def test_a_board_without_psram_skips_sh_with_the_printed_line(profile):
    assert "sh" not in tracked_profile(profile)["apps_flash"]
    skipped = {m: why for m, _g, why in _expansion(profile).skipped}
    assert "capability 'psram' not available" in skipped.get("sh", ""), skipped


def test_the_psram_boards_carry_sh():
    for name in ("t-embed-default", "t-embed-full", "t-embed-release", "t-embed-gfx",
                 "guition-jc4880p443c-default"):
        assert "sh" in tracked_profile(name)["apps_flash"], name


# --- every member declares what it needs ---------------------------------------

NEEDS = {
    "sh": {"psram"}, "edit": {"display", "input_events"}, "companion": {"companion"},
    "usbmode": {"usb_cdc"}, "evtest": {"input_events"},
    "iw": {"wifi"}, "wpa_cli": {"wifi"}, "ping": {"net"}, "i2cget": {"i2c"},
    "i2cset": {"i2c"}, "i2ctransfer": {"i2c"}, "i2c_watch": {"i2c"}, "i2cdetect": {"i2c"}, "shot": {"screen"}, "sd": {"sd_card"}, "umount": {"sd_card"},
    "mkfs.vfat": {"sd_card"}, "power": {"wake_pin"},
}


@pytest.mark.parametrize("app, needs", sorted(NEEDS.items()))
def test_a_member_declares_the_capability_it_needs(app, needs):
    declared = set(_tracked_manifests()[app].get("capabilities") or [])
    assert needs <= declared, (app, declared)
    assert declared <= set(capabilities.CAPABILITY_MAP)


def test_the_group_holds_the_four_bins_that_were_left_out_for_a_capability():
    group = yaml.safe_load(blob("profiles/groups/cli-core.yaml"))
    assert not set(group.get("excluded") or {}) & {"sh", "edit", "companion", "usbmode"}
    assert {"sh", "edit", "companion", "usbmode"} <= set(group["members"])


@pytest.mark.parametrize("cap, board, expected", [
    ("psram", {"psram_size_mb": 8}, True),
    ("psram", {"psram_size_mb": 0}, False),
    ("psram", {}, False),
    ("i2c", {"i2c": [{"id": 0}]}, True),
    ("i2c", {}, False),
    ("power_supply", {"battery": {"type": "adc_simple"}}, True),
    ("power_supply", {}, False),
    ("input_events", {"buttons": [{"pin": 1}]}, True),
    ("input_events", {"encoder": {"a": 1}}, True),
    ("input_events", {"keyboard_matrix": {"type": "ioMatrix"}}, True),
    ("input_events", {"display": {"width": 1}}, False),
    ("screen", {"display": {"width": 1}}, True),
    ("screen", {}, False),
    ("sd_card", {}, True),
    ("sd_card", {"has_sd": True}, True),
    ("sd_card", {"has_sd": False}, False),
    ("wake_pin", {"power": {"wake_pin": {"pin": 0}}}, True),
    ("wake_pin", {"power": {"screen_off_s": 60}}, False),
    ("wake_pin", {}, False),
])
def test_the_new_capabilities_follow_the_board_fact(cap, board, expected):
    cfg = {"board": {"name": "t", **board}}
    why = capabilities.unavailable([cap], cfg)
    assert (why is None) is expected, why


def test_the_new_capabilities_name_the_board_fact_they_lack():
    why = capabilities.unavailable(["psram"], {"board": {"psram_size_mb": 0}})
    assert "psram" in why and "psram_size_mb" in why


def test_expand_doc_of_a_planted_group_skips_a_psram_member_on_a_plain_board(tmp_path):
    write_group(tmp_path, "g", ["sh", "ls"])
    doc = {"name": "p", "board": "m5stack-core", "apps_flash": [{"group": "g"}]}
    assert expand_doc(doc, tmp_path)["apps_flash"] == ["ls"]
    doc = {"name": "p", "board": "lilygo-t-embed-cc1101", "apps_flash": [{"group": "g"}]}
    assert expand_doc(doc, tmp_path)["apps_flash"] == ["sh", "ls"]


# --- the board script (the run itself is the orchestrator's board run) ----------

DEFAULTS = ("cardputer-default", "t-embed-default", "guition-jc4880p443c-default",
            "m5stack-core-default")


def test_the_board_script_parses_and_its_programs_are_in_every_default_image(tmp_path):
    from dbt import shell

    copy = tmp_path / "profile-groups-02.yaml"
    copy.write_text(blob("tests/board/profile-groups-02.yaml"), encoding="utf-8")
    steps = shell.parse_script(copy)
    commands = [s["command"] for s in steps if s["kind"] == "run"]
    assert any(c.startswith("for ") for c in commands)
    assert any("| grep" in c and "| head" in c for c in commands)
    assert "sleep 1" in commands and "ps" in commands
    assert all("/sd" not in c and "ping" not in c for c in commands)
    needed = {"grep", "head", "sleep", "ps"}
    for name in DEFAULTS:
        apps = set(tracked_profile(name)["apps_flash"])
        assert needed <= apps, (name, sorted(needed - apps))
        has_psram = capabilities.board_has_psram(_board_of(tracked_profile(name)["board"]))
        assert ("sh" in apps) is has_psram, name


# --- report(): what it prints ---------------------------------------------------

def _report_profile(**lists) -> dict:
    return {"name": "p", "board": "m5stack-core", "apps_flash": [], "apps_sd": [], **lists}


def _plant(monkeypatch, tmp_path, members, skip=()):
    write_group(tmp_path, "g", members)
    monkeypatch.setattr(profile_groups, "_root", lambda: tmp_path)
    monkeypatch.setattr(profile_groups, "_unusable_for", lambda profile, root: (
        lambda app: "capability 'psram' not available" if app in skip else None))
    profile_groups._MEMO.clear()


def test_report_prints_one_skip_line_for_a_member_skipped_in_both_lists(tmp_path, monkeypatch,
                                                                       capsys):
    _plant(monkeypatch, tmp_path, ["ls", "sh"], skip=("sh",))
    profile_groups.report(_report_profile(apps_flash=[{"group": "g"}], apps_sd=[{"group": "g"}]))
    assert capsys.readouterr().out.count("member 'sh' skipped") == 1


def test_report_hides_the_flash_copy_wins_line_for_a_group_in_both_lists(tmp_path, monkeypatch,
                                                                         capsys):
    _plant(monkeypatch, tmp_path, ["ls", "cat"])
    profile_groups.report(_report_profile(apps_flash=[{"group": "g"}], apps_sd=[{"group": "g"}]))
    assert "flash copy wins" not in capsys.readouterr().out
    profile_groups._MEMO.clear()
    profile_groups.report(_report_profile(apps_flash=[{"group": "g"}], apps_sd=["ls"]))
    assert "'ls' is in apps_flash and apps_sd" in capsys.readouterr().out


def test_the_per_kind_sh_board_scripts_parse_and_expect_the_right_answer(tmp_path):
    from dbt import shell

    # The plain script looks at flash: a card may hold an old sh.dap, which the shell would run.
    for name, command, status, needle in (("psram", "sh -c", 0, "^viash$"),
                                          ("plain", "ls /bin/sh.dap", 1, "No such file")):
        copy = tmp_path / f"{name}.yaml"
        copy.write_text(blob(f"tests/board/profile-groups-02-sh-{name}.yaml"), encoding="utf-8")
        runs = [s for s in shell.parse_script(copy) if s["kind"] == "run"]
        assert len(runs) == 1 and runs[0]["command"].startswith(command), name
        assert needle in repr(runs[0]["expect"]), name
        assert runs[0]["status"] == status, name
