"""LINUX-01 Scope 5 (AC5) — every bin under apps/system/bin/ reads its argv.

A bin that never reads argv ignores every flag it is given (`ps -Z`, `free -x`
used to run as plain `ps` and `free`). ADR 083 §1 says a command refuses an
option it does not implement, which it cannot do without looking at argv.

Detection rule: a bin directory passes when at least one of its tracked `.c`
files, comments stripped, calls one of ARGV_READERS: the shared
`duneos_bin_args` family of bin_args.h, or a per-command parser that is itself
built on it and lives in the same directory or in the SDK (listed here, with the
reason).
Sources are read from the git index (`git ls-files` + `git show :path`), never
the working tree, so the gate measures what is committed.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
BIN_ROOT = "apps/system/bin"

# Reading argv: the exec-args reader and its option parser, plus the command
# parsers whose argv comes from `duneos_bin_args` in the same directory.
ARGV_READERS = (
    "duneos_bin_args(",
    "duneos_bin_args_raw(",
    "duneos_bin_getopts(",
    "sd_cli_parse(",
    "kill_cli_run(",
    "ifc_parse(",
    "iw_join_parse(",
    "ifu_sys_main(",      # sdk/net/ifupdown_sys.c: duneos_bin_args, shared by ifup and ifdown
    "gpiot_args(",        # gpioget/gpiotools_sys.h: duneos_bin_args_raw, shared by the three gpio tools
    "i2ct_args(",         # i2cget/i2ctools_sys.h: duneos_bin_args_raw, shared by the three i2c tools
)

_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_text(path: str) -> str:
    return _git("show", f":{path}")


def strip_comments(source: str) -> str:
    return _COMMENT.sub(" ", source)


def reads_argv(sources: list[str]) -> bool:
    """True when any source (comments ignored) calls an ARGV_READERS entry."""
    return any(reader in strip_comments(src)
               for src in sources for reader in ARGV_READERS)


def _bin_sources() -> dict[str, list[str]]:
    by_dir: dict[str, list[str]] = {}
    for path in _git("ls-files", "--", BIN_ROOT).splitlines():
        parts = Path(path).parts
        if len(parts) == 5 and path.endswith(".c"):
            by_dir.setdefault(parts[3], []).append(path)
    return by_dir


BIN_FILES = _bin_sources()


def test_the_scan_finds_the_bins():
    """Guard against a vacuous suite: the scan must see real bins."""
    assert {"ps", "free", "dmesg", "gpioget", "i2cget", "evtest", "services", "grep",
            "start"} <= set(BIN_FILES)


@pytest.mark.parametrize("name", sorted(BIN_FILES))
def test_bin_reads_its_argv(name):
    sources = [_tracked_text(p) for p in BIN_FILES[name]]
    assert reads_argv(sources), (
        f"{BIN_ROOT}/{name} never reads argv (duneos_bin_args / "
        f"duneos_bin_getopts): it would ignore every flag instead of "
        f"refusing an unknown one")


def test_self_proof_a_bin_that_ignores_argv_is_caught():
    ignoring = "void app_main(void)\n{\n    puts(\"hi\");\n}\n"
    assert not reads_argv([ignoring])


def test_self_proof_a_comment_does_not_count_as_reading_argv():
    commented = ("/* TODO: duneos_bin_args( ) */\n"
                 "void app_main(void) { /* duneos_bin_getopts( */ }\n")
    assert not reads_argv([commented])


def test_self_proof_a_bin_that_reads_argv_passes():
    reading = ("void app_main(void)\n{\n"
               "    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);\n"
               "}\n")
    assert reads_argv([reading])
    assert reads_argv(["x", "int r = duneos_bin_getopts(argc, argv, \"\", &o);"])
