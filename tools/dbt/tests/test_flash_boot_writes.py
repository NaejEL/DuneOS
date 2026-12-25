"""FLASH-BOOT-01 (AC6): the boot path opens a file for writing in two places only.

`kernel/duneos_kernel/src/vfs.c` runs on every boot. Its writable `open` calls are the
provisioning of a missing blob into `/bin` and the `/board.info` rewrite, which
`board_info_sync()` (board_info.h) reaches only after the compare (`board_info_cmp_end()`) says the file
is out of date; `write_board_info()` runs it with `board_info_open` as the file. A third one is a new flash writer on an ordinary boot: this fails until it is
looked at and the allow-list below names it.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
VFS_C = "kernel/duneos_kernel/src/vfs.c"

# sd_probe_run writes under /sd/duneos-test only and exists only in the --sd-probe kernel
# (SDPROBE_FAIL_CMD25); it is the one writer here that is not a flash writer.
ALLOWED_WRITERS = {"duneos_vfs_provision_flash": 1, "board_info_open": 1, "sd_probe_run": 1}
BOARD_INFO_H = "kernel/duneos_kernel/src/board_info.h"

WRITABLE_FLAGS = re.compile(r"\bO_(WRONLY|RDWR|CREAT|TRUNC|APPEND)\b")
FOPEN_WRITE = re.compile(r"\bfopen\s*\([^;]*\"[^\"]*[wa+][^\"]*\"")
FUNCTION_HEAD = re.compile(r"^(?:static\s+)?(?:inline\s+)?(?:__attribute__\(\(\w+\)\)\s+)?[A-Za-z_][\w \*]*?\b(\w+)\s*\([^;{]*\)\s*\{?\s*$")


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m.group(0).count("\n"),
                  text, flags=re.S)


def writers(text: str) -> list[tuple[int, str]]:
    """(line, enclosing function) of every writable open in `text`."""
    found = []
    current = "<file scope>"
    for number, line in enumerate(_strip_c(text).splitlines(), start=1):
        head = FUNCTION_HEAD.match(line)
        if head and not line.startswith((" ", "\t")):
            current = head.group(1)
        if WRITABLE_FLAGS.search(line) or FOPEN_WRITE.search(line):
            found.append((number, current))
    return found


def unexpected(text: str) -> list[tuple[int, str]]:
    return [(n, fn) for n, fn in writers(text) if fn not in ALLOWED_WRITERS]


def counts(text: str) -> dict[str, int]:
    found: dict[str, int] = {}
    for _, fn in writers(text):
        found[fn] = found.get(fn, 0) + 1
    return found


def _function_body(text: str, name: str) -> str:
    start = re.search(rf"^[^\n]*\b{name}\s*\([^;{{]*\)\s*\n?\{{", text, flags=re.M)
    assert start, f"{name} not found"
    depth, i = 0, text.index("{", start.start())
    begin = i
    while True:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
        if depth == 0:
            return text[begin:i]


def guarded(sync_body: str) -> bool:
    """The write open comes after a board_info_cmp_end() whose result gates it."""
    body = _strip_c(sync_body)
    stale = body.find("board_info_cmp_end(")
    write = body.find("open(ctx, true)")
    return 0 <= stale < write and re.search(r"if\s*\(\s*!\s*stale\s*\)\s*return", body) is not None


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _vfs_c() -> str:
    return _show(VFS_C)


def test_vfs_c_opens_for_writing_only_where_it_is_known():
    assert unexpected(_vfs_c()) == []


def test_the_scan_is_not_vacuous():
    """LEG-38: a scan that found nothing would be green on any tree."""
    found = counts(_vfs_c())
    assert found == ALLOWED_WRITERS, \
        f"a writer moved, was renamed or was added: re-read this test ({found})"


def test_board_info_is_written_only_through_the_stale_guard():
    sync = _function_body(_show(BOARD_INFO_H), "board_info_sync")
    assert guarded(sync)
    run = _strip_c(_function_body(_vfs_c(), "write_board_info"))
    assert "board_info_sync(" in run and "k_info_io" in run
    assert "board_info_cmp_end" not in run and "O_WRONLY" not in run


def test_removing_the_guard_is_caught():
    sync = _function_body(_show(BOARD_INFO_H), "board_info_sync")
    assert guarded(sync)
    assert not guarded(sync.replace("if (!stale) return 0;", ""))
    assert not guarded(sync.replace("board_info_cmp_end(", "board_info_other("))
    unguarded = sync.replace("rc != 0 || board_info_cmp_end(&cmp)", "true")
    assert unguarded != sync and not guarded(unguarded)


def test_the_scan_catches_a_new_writer(tmp_path):
    base = (
        "static int board_info_open(void *ctx, bool w)\n{\n"
        "    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);\n}\n"
    )
    assert unexpected(base) == []

    added = base + (
        "static void note_boot(void)\n{\n"
        "    int fd = open(\"/boot.count\", O_WRONLY | O_APPEND);\n}\n"
    )
    assert [fn for _, fn in unexpected(added)] == ["note_boot"]

    stdio = base + (
        "static void note_boot(void)\n{\n"
        "    FILE *f = fopen(\"/boot.log\", \"a\");\n}\n"
    )
    assert [fn for _, fn in unexpected(stdio)] == ["note_boot"]

    commented = base + "/* open(p, O_WRONLY) is what the old code did */\n"
    assert unexpected(commented) == []

    (tmp_path / "vfs.c").write_text(added)
    assert unexpected((tmp_path / "vfs.c").read_text())
