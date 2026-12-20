"""APP-DATA-01 — an asset is a file read or served in chunks, never compiled into an image.

An ET_REL app's `.rodata` is resident RAM for as long as it runs. This scan reads
the git index (never the working tree) and fails on any tracked C source under
`apps/` or `sdk/` that embeds what looks like an asset:

  a. a string literal, after adjacent-literal concatenation, over 2048 bytes;
  b. a brace initializer with more than 1024 integer or character literals;
  c. an `#include` of a file whose extension is not .h, .c or .inc;
  d. `.incbin`.

`tools/dbt/embedded_assets_allow.yaml` lists the exceptions, each with a reason;
an entry that matches no current hit fails the test too.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
ALLOW_FILE = "tools/dbt/embedded_assets_allow.yaml"

MAX_LITERAL_BYTES = 2048
MAX_INITIALIZER_ITEMS = 1024
INCLUDE_EXTENSIONS = {".h", ".c", ".inc"}
SCANNED_SUFFIXES = (".c", ".h", ".inc")
SCANNED_ROOTS = ("apps", "sdk")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


_TOKEN = re.compile(r'''
    (?P<comment>/\*.*?\*/|//[^\n]*)
  | (?P<string>"(?:\\.|[^"\\\n])*")
  | (?P<char>'(?:\\.|[^'\\\n])+')
  | (?P<number>0[xX][0-9A-Fa-f]+[uUlL]*|\d+(?:\.\d*)?(?:[eE][+-]?\d+)?[uUlLfF]*)
  | (?P<ident>[A-Za-z_]\w*)
  | (?P<punct>\S)
''', re.VERBOSE | re.DOTALL)

_ESCAPE = re.compile(r'\\(?:x[0-9A-Fa-f]+|[0-7]{1,3}|.)', re.DOTALL)


def _literal_bytes(token: str) -> int:
    body = token[1:-1]
    return len(_ESCAPE.sub("\0", body).encode("utf-8"))


def _tokens(text: str):
    text = text.replace("\\\r\n", "").replace("\\\n", "")
    for m in _TOKEN.finditer(text):
        kind = m.lastgroup
        if kind != "comment":
            yield kind, m.group()


def longest_literal(text: str) -> int:
    best = run = 0
    for kind, tok in _tokens(text):
        if kind == "string":
            run += _literal_bytes(tok)
            best = max(best, run)
        else:
            run = 0
    return best


def _is_integer(tok: str) -> bool:
    return tok[:2].lower() == "0x" or re.fullmatch(r"\d+[uUlL]*", tok) is not None


def largest_initializer(text: str) -> int:
    """The most integer/character literals inside one outermost `= { ... }`."""
    best, depth, count, prev = 0, 0, 0, ""
    for kind, tok in _tokens(text):
        if depth == 0:
            if tok == "{" and prev == "=":
                depth, count = 1, 0
        else:
            if tok == "{":
                depth += 1
            elif tok == "}":
                depth -= 1
                if depth == 0:
                    best = max(best, count)
            elif kind == "char" or (kind == "number" and _is_integer(tok)):
                count += 1
        prev = tok
    return best


_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"\n]+)[>"]', re.MULTILINE)


def bad_includes(text: str) -> list[str]:
    return [name for name in _INCLUDE.findall(text)
            if Path(name).suffix not in INCLUDE_EXTENSIONS]


def has_incbin(text: str) -> bool:
    return ".incbin" in text


def hits_in(text: str) -> list[str]:
    out = []
    n = longest_literal(text)
    if n > MAX_LITERAL_BYTES:
        out.append(f"string literal of {n} bytes (limit {MAX_LITERAL_BYTES})")
    n = largest_initializer(text)
    if n > MAX_INITIALIZER_ITEMS:
        out.append(f"brace initializer of {n} literals (limit {MAX_INITIALIZER_ITEMS})")
    out += [f"#include of '{name}', not a .h/.c/.inc file" for name in bad_includes(text)]
    if has_incbin(text):
        out.append(".incbin")
    return out


def tracked_sources() -> list[str]:
    return [p for p in _git("ls-files", "--", *SCANNED_ROOTS).splitlines()
            if p.endswith(SCANNED_SUFFIXES)]


def scan_tree() -> dict[str, list[str]]:
    found = {}
    for path in tracked_sources():
        hits = hits_in(_git("show", f":{path}"))
        if hits:
            found[path] = hits
    return found


def load_allow() -> list[dict]:
    entries = yaml.safe_load(_git("show", f":{ALLOW_FILE}")) or []
    assert isinstance(entries, list), f"{ALLOW_FILE} must be a list"
    return entries


# --- the four rules fire, on synthetic sources ------------------------------

def test_rule_a_long_string_literal_fires():
    assert hits_in('const char x[] = "' + "a" * 2049 + '";\n')
    pieces = "\n".join(f'    "{"b" * 1000}"' for _ in range(3))
    assert any("string literal" in h for h in hits_in(f"const char y[] =\n{pieces};\n"))


def test_rule_a_a_2048_byte_literal_does_not_fire():
    assert hits_in('const char x[] = "' + "a" * 2048 + '";\n') == []
    two = '"' + "a" * 1500 + '"; const char *b = "' + "a" * 1500 + '"'
    assert hits_in("const char *a = " + two + ";\n") == []


def test_rule_b_large_initializer_fires():
    big = ", ".join(["0x41"] * 1025)
    assert any("brace initializer" in h for h in hits_in(f"static const unsigned char t[] = {{ {big} }};\n"))
    chars = ", ".join(["'a'"] * 1100)
    assert hits_in(f"static const char t[] = {{ {chars} }};\n")
    assert hits_in("static const unsigned char t[] = { " + ", ".join(["7"] * 1024) + " };\n") == []


def test_rule_c_non_source_include_fires():
    assert bad_includes('#include "logo.png"\n') == ["logo.png"]
    assert bad_includes("#include <duneos/gfx.h>\n#include \"table.inc\"\n#include \"a.c\"\n") == []
    assert bad_includes("# include <font.bin>\n") == ["font.bin"]


def test_rule_d_incbin_fires():
    assert hits_in('__asm__(".incbin \\"logo.bin\\"");\n')
    assert hits_in("int x;\n") == []


# --- the tree --------------------------------------------------------------

def test_allow_entries_carry_a_reason():
    for entry in load_allow():
        assert isinstance(entry, dict), entry
        assert entry.get("path"), entry
        assert str(entry.get("reason", "")).strip(), f"{entry.get('path')}: no reason"


def test_no_tracked_source_embeds_an_asset():
    allowed = {e["path"] for e in load_allow()}
    unlisted = {p: h for p, h in scan_tree().items() if p not in allowed}
    assert not unlisted, (
        "a file read or served in chunks, not an array in .rodata (resident RAM):\n"
        + "\n".join(f"  {p}: {'; '.join(h)}" for p, h in sorted(unlisted.items()))
        + f"\nList a justified exception in {ALLOW_FILE}.")


def test_every_allow_entry_matches_a_current_hit():
    found = scan_tree()
    stale = [e["path"] for e in load_allow() if e["path"] not in found]
    assert not stale, f"{ALLOW_FILE} lists paths that trip no rule any more: {stale}"
