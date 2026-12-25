"""BENCH-FIX-01 — the daemon stages of `dbt system size` replay the profile's own boot.
`splash` and `networking` load and leave: a resident service loaded between them keeps
their two holes apart, and a daemon that is 272 B larger than the first hole is refused
once Settings is resident. Every capacity file and ELF is built under tmp_path (LEG-38)."""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt import rambudget  # noqa: E402
from test_rambudget import stage_elfs, stage_profile, stage_run, stage_section  # noqa: E402

SIZES = {"kb_iomatrix": 2804, "usb_shell": 23372, "syslogd": 1368, "launcher": 20244,
         "settings": 27636, "hostapd": 5876, "splash": 5604}


def splash_first(prof):
    entries = prof["init_flash"]
    moved = [e for e in entries if "splash" in e["path"]]
    prof["init_flash"] = moved + [e for e in entries if e not in moved]
    return prof


def test_splash_loaded_first_leaves_a_hole_the_daemon_misses(tmp_path):
    rc, out = stage_run(tmp_path, stage_elfs(settings=27636), prof=splash_first(stage_profile()))
    stage = stage_section(out, "hostapd")
    assert rc >= 1
    assert "✗" in stage and "exec placement, sequence a" in stage


def test_splash_loaded_after_the_resident_services_joins_the_free_run(tmp_path):
    rc, out = stage_run(tmp_path, stage_elfs(settings=27636))
    stage = stage_section(out, "hostapd")
    assert rc == 0 and "✗" not in stage
    assert "exec placement, sequences a-d" in stage


def test_the_boot_is_the_profiles_init_order_with_the_launcher_last():
    split = rambudget.profile_boot(splash_first(stage_profile()), SIZES)
    joined = rambudget.profile_boot(stage_profile(), SIZES)
    assert split[0] == ("load", "splash")
    assert joined.index(("load", "splash")) > joined.index(("load", "syslogd"))
    assert split[-1] == joined[-1] == ("load", "launcher")
