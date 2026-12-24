"""LINUX-01 Scope 3 (AC3) — a bin's diagnostics go to stderr, never to stdout.

A `>` in the shell captures fd 1 only. When `ls /nonexistent > f` filed its
error line in `f`, the user saw nothing and a script could not tell the error
from the data. Two rules keep it on fd 2, both read from the git index
(`git ls-files` + `git show :path`), never the working tree.

1. The header. `duneos_bin_err` and `duneos_bin_badopt` in
   kernel/duneos_kernel/include/duneos/bin_args.h may only `write` to
   STDERR_FILENO (or the literal 2) and must write at least once.

2. The bins. Every string literal that starts with `"<cmd>: ` in a `.c`/`.h`
   file of apps/system/bin/<cmd>/ is a diagnostic line, and the statement that
   holds it must be one of
     a. a call to a stderr writer: duneos_bin_err, duneos_bin_badopt, errf, err,
        diag, refuse, or a `write(STDERR_FILENO, ...)`;
     b. a formatter into a buffer (snprintf, vsnprintf, sprintf), provided the
        rest of the enclosing block does not hand that buffer to a stdout
        sink: `write(STDOUT_FILENO, buf, ...)`, out/outn/outf/put/emit/emitln/
        say_line/sh_out/sh_outln(buf...), or the one-argument say(buf);
     c. a literal listed in SUCCESS_ON_STDOUT: the few normal result lines
        that carry the command prefix (`start: 'x' started`), which belong on
        stdout.
   Anything else (outf("ls: ..."), write(STDOUT_FILENO, "cat: ...", n)) fails.
   Comments and the inside of string literals are ignored when looking for
   structure; the rule is lexical, not a proof.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
BIN_ROOT = "apps/system/bin"
HEADER = "kernel/duneos_kernel/include/duneos/bin_args.h"

STDERR_WRITERS = ("duneos_bin_err", "duneos_bin_badopt", "errf", "err", "diag",
                  "refuse")
STDOUT_SINKS = ("out", "outn", "outf", "put", "emit", "emitln", "say_line",
                "sh_out", "sh_outln")

# cmd -> substrings of literals that are normal output, not diagnostics.
SUCCESS_ON_STDOUT = {
    "start": ("started",),
    "stop": ("stopped",),
    "restart": ("queued",),
    "shot": ("%s",),
    "companion": ("updated", "written"),
}

_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'')
_CALL = r"\b(?:%s)\s*\("


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_text(path: str) -> str:
    return _git("show", f":{path}")


def strip_comments(source: str) -> str:
    return _COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), source)


def _mask(source: str) -> str:
    """Same length as `source`, string contents blanked: only structure left."""
    return _STRING.sub(lambda m: m.group(0)[0] + "x" * (len(m.group(0)) - 2)
                       + m.group(0)[-1], source)


def _block_end(masked: str, start: int) -> int:
    depth = 0
    for i in range(start, len(masked)):
        if masked[i] == "{":
            depth += 1
        elif masked[i] == "}":
            depth -= 1
            if depth < 0:
                return i
    return len(masked)


def header_violations(header: str) -> list[str]:
    """Problems in duneos_bin_err / duneos_bin_badopt of a bin_args.h text."""
    masked = _mask(strip_comments(header))
    problems = []
    for fn in ("duneos_bin_err", "duneos_bin_badopt"):
        m = re.search(r"\b%s\s*\([^)]*\)\s*\{" % fn, masked)
        if not m:
            problems.append(f"{fn} is not defined in the header")
            continue
        body = masked[m.end():_block_end(masked, m.end())]
        writes = re.findall(r"\bwrite\s*\(\s*([^,]+?)\s*,", body)
        if not writes:
            problems.append(f"{fn} never writes")
        for fd in writes:
            if fd not in ("STDERR_FILENO", "2"):
                problems.append(f"{fn} writes to {fd}, not STDERR_FILENO")
        if "STDOUT_FILENO" in body:
            problems.append(f"{fn} mentions STDOUT_FILENO")
    return problems


def bin_violations(cmd: str, source: str) -> list[str]:
    """Diagnostic literals of `cmd` that can reach stdout, one message each."""
    clean = strip_comments(source)
    masked = _mask(clean)
    spans = {m.start() for m in _STRING.finditer(clean)}
    problems = []
    for m in re.finditer(r'"%s: ' % re.escape(cmd), clean):
        if m.start() not in spans:
            continue
        literal = clean[m.start():_STRING.match(clean, m.start()).end()]
        if any(ok in literal for ok in SUCCESS_ON_STDOUT.get(cmd, ())):
            continue
        begin = max(masked.rfind(c, 0, m.start()) for c in ";{}") + 1
        end = masked.find(";", m.start())
        end = len(masked) if end < 0 else end
        stmt = masked[begin:end]
        if (re.search(_CALL % "|".join(STDERR_WRITERS), stmt)
                or "STDERR_FILENO" in stmt):
            continue
        fmt = re.search(r"\b(?:v?snprintf|sprintf)\s*\(\s*(\w+)", stmt)
        if fmt:
            buf = re.escape(fmt.group(1))
            rest = masked[end:_block_end(masked, end)]
            sink = (r"write\s*\(\s*STDOUT_FILENO\s*,\s*%s\b" % buf,
                    (_CALL % "|".join(STDOUT_SINKS)) + r"\s*%s\s*[,)]" % buf,
                    r"\bsay\s*\(\s*%s\s*\)" % buf)
            if not any(re.search(s, rest) for s in sink):
                continue
        line = clean.count("\n", 0, m.start()) + 1
        problems.append(f"line {line}: {literal} reaches stdout")
    return problems


def _bin_sources() -> dict[str, list[str]]:
    by_dir: dict[str, list[str]] = {}
    for path in _git("ls-files", "--", BIN_ROOT).splitlines():
        parts = Path(path).parts
        if len(parts) == 5 and path.endswith((".c", ".h")):
            by_dir.setdefault(parts[3], []).append(path)
    return by_dir


BIN_FILES = _bin_sources()
BIN_PATHS = sorted(p for paths in BIN_FILES.values() for p in paths)


def test_the_scan_finds_the_bins():
    """Guard against a vacuous suite (LEG-38): real bins, real diagnostics."""
    assert {"ls", "cat", "grep", "start", "services"} <= set(BIN_FILES)
    assert _tracked_text(HEADER).count("duneos_bin_err") >= 1


def test_bin_args_diagnostics_write_to_stderr():
    assert header_violations(_tracked_text(HEADER)) == []


@pytest.mark.parametrize("path", BIN_PATHS)
def test_bin_diagnostics_stay_off_stdout(path):
    cmd = Path(path).parts[3]
    assert bin_violations(cmd, _tracked_text(path)) == [], (
        f"{path}: a line starting with '{cmd}: ' can reach stdout; use "
        f"duneos_bin_err/duneos_bin_badopt (stderr)")


# --- self-proof: the rules must catch a violation and pass a clean source ----

def test_self_proof_header_writing_to_stdout_is_caught():
    bad = ("static inline void duneos_bin_err(const char *cmd, const char *msg)\n"
           "{\n    char b[8];\n    write(STDOUT_FILENO, b, 1);\n}\n"
           "static inline void duneos_bin_badopt(const char *c, char b, const char *u)\n"
           "{\n    write(STDERR_FILENO, u, 1);\n}\n")
    problems = header_violations(bad)
    assert any("duneos_bin_err writes to STDOUT_FILENO" in p for p in problems)


def test_self_proof_header_writing_to_stderr_passes():
    good = ("static inline void duneos_bin_err(const char *cmd, const char *msg)\n"
            "{\n    write(STDERR_FILENO, msg, 1);\n}\n"
            "static inline void duneos_bin_badopt(const char *c, char b, const char *u)\n"
            "{\n    write(2, u, 1);\n}\n")
    assert header_violations(good) == []


def test_self_proof_header_missing_function_is_caught():
    assert header_violations("static inline void other(void) {}\n")


@pytest.mark.parametrize("source", [
    'void f(void) { outf("ls: %s: %s\\r\\n", p, e); }',
    'void f(void) { write(STDOUT_FILENO, "ls: bad\\n", 8); }',
    'void f(void) { char m[9]; snprintf(m, 9, "ls: bad"); write(STDOUT_FILENO, m, 7); }',
    'void f(void) { char m[9]; snprintf(m, 9, "ls: bad"); out(m); }',
])
def test_self_proof_a_diagnostic_on_stdout_is_caught(source):
    assert bin_violations("ls", source)


@pytest.mark.parametrize("source", [
    'void f(void) { errf("ls: %s: %s\\r\\n", p, e); }',
    'void f(void) { duneos_bin_err("ls", "ls: bad"); }',
    'void f(void) { write(STDERR_FILENO, "ls: bad\\n", 8); }',
    'void f(void) { char m[9]; snprintf(m, 9, "ls: bad"); duneos_bin_err("ls", m); }',
    '/* ls: outf("ls: x") */ void f(void) { puts("see ls: x"); }',
    'void f(void) { if (x) { char m[9]; snprintf(m, 9, "ls: bad"); errf("%s", m); }\n'
    '  else { out(m); } }',
])
def test_self_proof_a_diagnostic_on_stderr_passes(source):
    assert bin_violations("ls", source) == []


def test_self_proof_a_listed_success_line_may_use_stdout():
    ok = 'void f(void) { char m[9]; snprintf(m, 9, "start: %s started"); write(STDOUT_FILENO, m, 3); }'
    assert bin_violations("start", ok) == []
    assert bin_violations("stop", ok.replace("start: ", "stop: ")) != []
