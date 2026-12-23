"""LINUX-03 — the daemons carry their Linux names, the state lives in /run, nothing logs to
flash, and `dbt system check` refuses a profile that still says the old names.

Tracked content is read from the git index (LEG-38): `git add` before running the suite.
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import system  # noqa: E402

OLD_NAME = re.compile(r"\b(wifi_daemon|telnet_shell|logd)\b")
OLD_STATE = re.compile(r"/tmp/state\b|/tmp/battery\b|/tmp/net_status\b|/tmp/companions\b")

# Where an old name is the point: the compat map and its warning, the check that refuses it, the
# legacy single-network file the migration still reads, and the tests that prove all that.
OLD_NAME_ALLOWED = {
    "kernel/duneos_kernel/src/init.c",
    "kernel/duneos_kernel/include/duneos/init.h",
    "tools/dbt/system.py",
    "apps/system/wpa_supplicant/wpa_supplicant.c",
    "apps/system/wpa_supplicant/wpa_migrate.h",
    "apps/system/wpa_supplicant/wpa_migrate.c",
    # the app list of a boot measured on the board names what ran then: not relabelled
    "boards/m5stack-cardputer/ram_budget.yaml",
    "boards/m5stack-core/ram_budget.yaml",
    "boards/lilygo-t-embed-cc1101/ram_budget.yaml",
}
# The M5Stack Core's board.yaml is outside this change; its comment still says wifi_daemon.
OUT_OF_SCOPE_COMMENTS = {"boards/m5stack-core/board.yaml"}
SCANNED = ("apps", "sdk", "boards", "profiles", "platform", "kernel", "arch", "libdune",
           "tests/board", "tools/dbt")
TEXT = (".c", ".h", ".yaml", ".py", ".cmake", ".txt", ".sh", ".conf", ".example")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def _tracked(*roots):
    return [f for f in _git("ls-files", *roots).split() if f.endswith(TEXT)]


def _show(path):
    return _git("show", f":{path}")


def _scanned_sources():
    for f in _tracked(*SCANNED):
        if f.startswith("tools/dbt/tests/") or f.startswith("tools/dbt/") and "/tests/" in f:
            continue
        yield f


def test_no_source_profile_init_or_board_script_names_a_retired_daemon():
    hits = []
    for f in _scanned_sources():
        if f in OLD_NAME_ALLOWED or f in OUT_OF_SCOPE_COMMENTS:
            continue
        for n, line in enumerate(_show(f).splitlines(), 1):
            if OLD_NAME.search(line):
                hits.append(f"{f}:{n}: {line.strip()[:80]}")
    assert not hits, "\n".join(hits[:20])


def test_no_tmp_state_path_is_left():
    hits = []
    for f in _scanned_sources():
        if f in OUT_OF_SCOPE_COMMENTS:
            continue
        for n, line in enumerate(_show(f).splitlines(), 1):
            if OLD_STATE.search(line):
                hits.append(f"{f}:{n}: {line.strip()[:80]}")
    assert not hits, "\n".join(hits[:20])


def test_the_daemons_exist_under_their_linux_names():
    tracked = set(_git("ls-files", "apps/system").split())
    for name in ("syslogd", "telnetd", "ntpd", "wpa_supplicant"):
        manifest = f"apps/system/{name}/duneos.yaml"
        assert manifest in tracked, manifest
        assert yaml.safe_load(_show(manifest))["name"] == name
    for gone in ("logd", "telnet_shell", "wifi_daemon", "btn_gpio"):
        assert not [f for f in tracked if f.startswith(f"apps/system/{gone}/")], gone


def test_a_daemon_with_a_linux_counterpart_does_not_read_the_etc_app_config():
    for daemon in ("syslogd", "telnetd", "ntpd", "wpa_supplicant", "hostapd", "dnsmasq",
                   "kb_iomatrix"):
        for f in _tracked(f"apps/system/{daemon}"):
            assert "duneos_config_path" not in _show(f), f


def test_a_retired_name_in_a_profile_is_refused_with_the_new_one():
    profile = {
        "name": "fixture", "board": "m5stack-cardputer",
        "apps_flash": ["wifi_daemon", "logd", "telnet_shell", "usb_shell"],
        "init_flash": [{"path": "/bin/wifi_daemon.dap", "restart": "always"},
                       {"path": "/bin/telnet_shell.dap", "after": "logd"}],
        "apps_sd": [], "init_sd": [],
    }
    text = "\n".join(system.legacy_names_errors(profile))
    for old, new in (("wifi_daemon", "wpa_supplicant"), ("logd", "syslogd"),
                     ("telnet_shell", "telnetd")):
        assert f"'{old}'" in text and f"'{new}'" in text
    assert "after" not in text.split("init_sd")[0] or "waits for" in text


def test_a_profile_with_the_new_names_passes_the_name_check():
    profile = {"name": "fixture", "board": "m5stack-cardputer",
               "apps_flash": ["wpa_supplicant", "syslogd", "telnetd", "ntpd"],
               "init_flash": [{"path": "/bin/syslogd.dap", "restart": "always"}],
               "apps_sd": [], "init_sd": []}
    assert system.legacy_names_errors(profile) == []


def test_system_check_exits_non_zero_naming_the_new_daemon(monkeypatch, tmp_path, capsys):
    board = "m5stack-cardputer"
    monkeypatch.setattr(system, "DUNEOS_ROOT", tmp_path)
    (tmp_path / "boards" / board).mkdir(parents=True)
    (tmp_path / "boards" / board / "board.yaml").write_text(f"board:\n  name: {board}\n")
    monkeypatch.setattr(system, "_read_sdkconfig", lambda b: [])
    monkeypatch.setattr(system, "_app_map", lambda: {"logd": tmp_path, "syslogd": tmp_path})
    monkeypatch.setattr(system, "load_manifest", lambda p: {"permissions": 0})
    monkeypatch.setattr(system, "validate_manifest", lambda m: None)
    monkeypatch.setattr(system, "check_app", lambda *a: [])
    rc = system.check_profile({"name": "fixture", "board": board, "apps_flash": ["logd"],
                               "init_flash": [], "apps_sd": [], "init_sd": []})
    out = capsys.readouterr().out
    assert rc != 0
    assert "syslogd" in out and "logd" in out


def test_system_check_runs_the_name_check():
    src = _show("tools/dbt/system.py")
    body = src[src.index("def check_profile("):]
    assert "legacy_names_errors(profile)" in body.split("\ndef ")[0]


def test_every_tracked_profile_uses_only_the_new_names():
    for path in _git("ls-files", "profiles").split():
        if not path.endswith("profile.yaml"):
            continue
        doc = yaml.safe_load(_show(path)) or {}
        names = [a for key in ("apps_flash", "apps_sd") for a in doc.get(key, []) if isinstance(a, str)]
        assert not set(names) & set(system.LEGACY_APP_NAMES), path
        for key in ("init_flash", "init_sd"):
            for e in doc.get(key, []):
                base = Path(e["path"]).name.removesuffix(".dap")
                assert base not in system.LEGACY_APP_NAMES, path


# --- no log on flash ----------------------------------------------------------------------

WRITE_FLAGS = re.compile(r"O_WRONLY|O_RDWR|O_CREAT|O_APPEND|O_TRUNC")
OPEN_CALL = re.compile(r'\b(open|fopen|creat)\s*\(\s*([A-Za-z_]\w*|"[^"]*")\s*,([^;]*)\)')
DEFINE = re.compile(r'^\s*#define\s+(\w+)\s+"([^"]*)"', re.M)
FLASH_LOG = re.compile(r'^(/log\b|/var/log\b|/data/.*log)')


def _is_write(mode_or_flags):
    if '"' in mode_or_flags:
        m = re.search(r'"([^"]*)"', mode_or_flags)
        return bool(m and re.search(r"[wa+]", m.group(1)))
    return bool(WRITE_FLAGS.search(mode_or_flags))


def _flash_log_writers(files):
    bad = []
    for f in files:
        text = _show(f)
        defs = dict(DEFINE.findall(text))
        for m in OPEN_CALL.finditer(text):
            target, flags = m.group(2), m.group(3)
            path = target.strip('"') if target.startswith('"') else defs.get(target)
            if path and FLASH_LOG.match(path) and _is_write(flags):
                bad.append(f"{f}: opens '{path}' for writing")
    return bad


def test_no_app_or_sdk_file_writes_a_log_on_a_flash_mount():
    files = [f for f in _tracked("apps", "sdk", "libdune") if f.endswith(".c")]
    assert files
    assert _flash_log_writers(files) == []


def test_the_checker_finds_a_log_written_on_flash(monkeypatch):
    sample = {
        "bad_a.c": 'int f(void){ return open("/var/log/x.log", O_WRONLY|O_CREAT); }',
        "bad_b.c": '#define P "/data/app/debug.log"\nint f(void){ return open(P, O_APPEND); }',
        "bad_c.c": 'void f(void){ fopen("/log/app.log", "a"); }',
        "ok_a.c": 'int f(void){ return open("/sd/var/log/x.log", O_WRONLY); }',
        "ok_b.c": 'int f(void){ return open("/var/log/x.log", O_RDONLY); }',
        "ok_c.c": 'int f(void){ return open("/data/app/state.yaml", O_WRONLY); }',
    }
    monkeypatch.setitem(globals(), "_show", lambda path: sample[path])
    found = _flash_log_writers(sorted(sample))
    assert [x.split(":")[0] for x in found] == ["bad_a.c", "bad_b.c", "bad_c.c"]


def test_dlog_has_no_flash_destination():
    text = _show("sdk/log/dlog.c") + _show("sdk/log/logfmt.c") + _show("sdk/log/include/duneos/logfmt.h")
    assert '"/sd/var/log"' in text
    assert not re.search(r'"(/log|/var/log|/data)[/"]', text)
