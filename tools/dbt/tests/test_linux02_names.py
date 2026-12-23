"""The commands carry their Linux names, and the old names are gone.

Read from the git index, never the working tree. Two rules:

1. The bins. `apps/system/bin` holds one directory per command: the Linux names are present
   (`killall`, `wpa_cli`, `fwupdmgr`, `logread`, `nano`, `evtest`, `i2cdetect`, `route`,
   `sleep`) and the old names (`fwupd`, `logs`, `edit`, `input`) are not. No compatibility
   file keeps one alive.

2. The callers. No profile, no board init file and no board script names an old command or
   an old verb as a command: `iw join|scan|status|reconnect`, `kill NAME`, `i2c scan`,
   `fwupd`, `logs`, `edit`, `input`, `ping HOST COUNT`, and `ifconfig`'s old `default via` line.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

# The board script that proves the old names answer `not found` has to type them.
NOT_FOUND_SCRIPT = "tests/board/linux-02-commands.yaml"
# The user's command reference lists each old name next to its replacement.
RENAMES_PAGE = "docs/user/commands.md"

NEW_BINS = ("killall", "wpa_cli", "fwupdmgr", "logread", "nano", "evtest", "i2cdetect",
            "route", "sleep")
OLD_BINS = ("fwupd", "logs", "edit", "input")

# What a script or a profile may no longer ask the shell to run.
OLD_COMMANDS = (
    re.compile(r"\biw (join|scan|status|reconnect|disconnect)\b"),
    re.compile(r"\bi2c scan\b"),
    re.compile(r"^\s*(-\s*)?command:\s*(fwupd|logs|edit|input)\b", re.M),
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
                                 "tests/board/*.yaml") if p != NOT_FOUND_SCRIPT]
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
