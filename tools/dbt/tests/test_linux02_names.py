"""The commands carry their Linux names, and the old names are gone.

Read from the git index, never the working tree. Two rules:

1. The bins. `apps/system/bin` holds one directory per command: the Linux names are present
   (`killall`, `wpa_cli`, `companion`, `logread`, `edit`, `evtest`, `i2cdetect`, `route`,
   `sleep`) and the old names (`fwupd`, `fwupdmgr`, `logs`, `nano`, `input`) are not. No compatibility
   file keeps one alive.

2. The callers. No profile, no board init file and no board script names an old command or
   an old verb as a command: `iw join|scan|status|reconnect`, `kill NAME`, `i2c scan`,
   `fwupd`, `fwupdmgr`, `logs`, `nano`, `input`, `ping HOST COUNT`, and `ifconfig`'s old `default via` line.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

# The board script that proves the old names are gone from flash has to type them.
NOT_FOUND_SCRIPT = "tests/board/linux-02-commands.yaml"
NOT_FOUND_SCRIPTS = {NOT_FOUND_SCRIPT, "tests/board/linux-05a-hardware.yaml"}
# The user's command reference lists each old name next to its replacement.
RENAMES_PAGE = "docs/user/commands.md"

NEW_BINS = ("killall", "wpa_cli", "companion", "logread", "edit", "evtest", "i2cdetect",
            "route", "sleep")
OLD_BINS = ("fwupd", "fwupdmgr", "logs", "nano", "input")

# What a script or a profile may no longer ask the shell to run.
OLD_COMMANDS = (
    re.compile(r"\biw (join|scan|status|reconnect|disconnect)\b"),
    re.compile(r"\bi2c scan\b"),
    re.compile(r"^\s*(-\s*)?command:\s*(fwupdmgr|fwupd|logs|nano|input)\b", re.M),
    re.compile(r"^\s*(-\s*)?command:\s*kill [A-Za-z_][\w.-]*\s*$", re.M),
    re.compile(r"\bping (?:-\w+ )*[A-Za-z0-9][\w.]* \d+\s*$", re.M),
    re.compile(r"^\s*- .*default via", re.M),   # the default route is `route -n`'s
)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(*patterns: str) -> list[str]:
    return [p for p in _git("ls-files", "--", *patterns).splitlines() if p]


def _blob(path: str) -> str:
    return _git("show", f":{path}")


def test_new_bins_exist_and_old_ones_do_not():
    bins = {p.split("/")[3] for p in _tracked("apps/system/bin") if p.count("/") >= 4}
    for name in NEW_BINS:
        assert name in bins, f"apps/system/bin/{name} is missing"
    for name in OLD_BINS:
        assert name not in bins, f"apps/system/bin/{name} must be gone (no alias)"


def test_no_caller_names_an_old_command():
    files = [p for p in _tracked("profiles/*.yaml", "profiles/**/*.yaml", "boards/*/init.yaml",
                                 "tests/board/*.yaml") if p not in NOT_FOUND_SCRIPTS]
    assert files
    bad = []
    for path in files:
        text = _blob(path)
        for pattern in OLD_COMMANDS:
            for m in pattern.finditer(text):
                bad.append(f"{path}: {m.group(0).strip()}")
    assert not bad, "old command names still in use:\n" + "\n".join(bad)


def test_user_docs_name_no_old_verb():
    pages = [p for p in _tracked("docs/user/*.md") if p != RENAMES_PAGE]
    assert pages
    bad = []
    for path in pages:
        text = _blob(path)
        for pattern in OLD_COMMANDS[:2]:
            for m in pattern.finditer(text):
                bad.append(f"{path}: {m.group(0).strip()}")
    assert not bad, "user docs still document an old verb:\n" + "\n".join(bad)


def test_bins_report_their_status_through_exit():
    # The loader calls app_main as `void (*)(void)`: a returned int is lost and every
    # status reads 0 on the board.
    bad = []
    for path in _tracked("apps/system/bin"):
        if not path.endswith(".c"):
            continue
        if re.search(r"^int\s+app_main\s*\(", _blob(path), re.M):
            bad.append(path)
    assert not bad, "app_main must be void and end through duneos_exit(rc):\n" + "\n".join(bad)


def test_profiles_ship_no_old_bin_by_name():
    files = _tracked("profiles/*/profile.yaml", "profiles/groups/*.yaml")
    assert files
    bad = []
    for path in files:
        for line in _blob(path).splitlines():
            token = line.strip().lstrip("-").strip().split("#")[0].strip().strip('"\'')
            if token.removesuffix(".dap") in OLD_BINS:
                bad.append(f"{path}: {line.strip()}")
    assert not bad, "profiles still list an old bin:\n" + "\n".join(bad)


# The two names a command may not take (ADR 083, "What a Linux name promises"): `nano` is
# driven by Ctrl chords and `fwupdmgr` needs the fwupd service. Only history (CHANGELOG, specs),
# ADR 083 itself, and the lines below that explain the refusal or are another word entirely.
REFUSED_NAMES = "nano|fwupdmgr"
WHOLE_FILES = (
    "CHANGELOG.md",
    "tools/dbt/tests/test_linux02_names.py",   # this test has to spell what it refuses
)
WHOLE_PREFIXES = ("specs/",)
ADR_TABLE = re.compile(r"^docs/adr/083-[^/]*\.md$")
ALLOWED_LINES = (
    ("docs/user/commands.md", "`nano` is the closest"),
    ("docs/user/commands.md", "`fwupdmgr` is the closest"),
    ("docs/user/commands.md", "`nano` is driven by Ctrl chords"),
    ("docs/user/commands.md", "`fwupdmgr` needs the fwupd service"),
    ("docs/audit-ram-2026-06.md", "Newlib **nano format**"),
    ("docs/audit-ram-2026-06.md", "P1.5 newlib nano"),
    ("tools/dbt/icons.py", "nano = root"),
    ("tools/dbt/icons.py", "sorted(nano.glob"),
    ("tools/dbt/icons.py", "-I{nano}"),
    (NOT_FOUND_SCRIPT, "command: ls /bin/fwupdmgr.dap"),
    (NOT_FOUND_SCRIPT, "command: ls /bin/nano.dap"),
)


def test_no_file_names_a_refused_command():
    # -I: a binary file is skipped. --cached: the index, every tracked file.
    hits = _git("grep", "--cached", "-I", "-n", "-w", "-E", REFUSED_NAMES, "--", ".")
    bad = []
    for entry in hits.splitlines():
        path, number, line = entry.split(":", 2)
        if path in WHOLE_FILES or path.startswith(WHOLE_PREFIXES) or ADR_TABLE.match(path):
            continue
        if any(path == p and fragment in line for p, fragment in ALLOWED_LINES):
            continue
        bad.append(f"{path}:{number}: {line.strip()[:80]}")
    assert not bad, "a refused command name is still used:\n" + "\n".join(bad)


def test_the_files_app_opens_text_in_the_edit_bin():
    source = _blob("apps/user/files/files.c")
    m = re.search(r'^#define\s+EDIT_APP\s+"([^"]+)"', source, re.M)
    assert m, "files.c no longer defines EDIT_APP"
    name = m.group(1)
    manifest = f"apps/system/bin/{name}/duneos.yaml"
    assert manifest in _tracked("apps/system/bin"), f"EDIT_APP {name!r} names no bin"
    assert re.search(r"^name:\s*edit\s*$", _blob(manifest), re.M), \
        f"{manifest} does not declare the name `edit`"
    assert name == "edit"
