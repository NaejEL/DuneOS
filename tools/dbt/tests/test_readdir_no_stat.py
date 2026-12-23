"""A directory walk trusts the type `readdir` gives and calls `stat` on an entry only
when that type is unknown (or the output needs more than the type).

On a LittleFS volume every `stat` is a walk of the path through the directory logs,
so a listing that stats each entry costs several times the reads of one that does
not. `ls` keeps its decision in ls_fmt.c (tests/host/test_ls_fmt.c); this test covers
the other six places that used to stat every entry.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

WALKERS = (
    "apps/system/bin/find/find.c",
    "apps/system/bin/rm/rm.c",
    "apps/system/bin/cp/cp.c",
    "apps/system/shell_core/shell_cmds.c",
    "apps/user/files/files.c",
    "apps/user/infrared/infrared.c",
)

_STAT_CALL = re.compile(r"\b(?:stat|is_dir)\s*\(")


def _loop_body(text: str, start: int) -> str:
    """The `{...}` block that follows `text[start:]`, braces matched."""
    open_at = text.find("{", start)
    if open_at < 0:
        return ""
    depth = 0
    for i in range(open_at, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[open_at:i + 1]
    return text[open_at:]


def stat_before_type(text: str) -> list:
    """Offsets of a stat call, inside a readdir loop, with no `d_type` before it."""
    found = []
    for walk in re.finditer(r"\breaddir\s*\(", text):
        body = _loop_body(text, walk.end())
        base = text.find(body, walk.end()) if body else 0
        for call in _STAT_CALL.finditer(body):
            if "d_type" not in body[:call.start()]:
                found.append(base + call.start())
    return found


def test_the_six_walkers_test_d_type_before_stat():
    for rel in WALKERS:
        text = (REPO_ROOT / rel).read_text(encoding="utf-8")
        assert "readdir(" in text, rel
        assert stat_before_type(text) == [], f"{rel}: stat on a directory entry without d_type"


def test_the_check_catches_a_stat_on_every_entry(tmp_path):
    bad = tmp_path / "bad.c"
    bad.write_text(
        "static void walk(DIR *d) {\n"
        "    struct dirent *e;\n"
        "    while ((e = readdir(d)) != NULL) {\n"
        "        struct stat st;\n"
        "        int isdir = (stat(e->d_name, &st) == 0 && S_ISDIR(st.st_mode));\n"
        "    }\n"
        "}\n",
        encoding="utf-8")
    assert stat_before_type(bad.read_text(encoding="utf-8"))

    good = tmp_path / "good.c"
    good.write_text(
        "static void walk(DIR *d) {\n"
        "    struct dirent *e;\n"
        "    while ((e = readdir(d)) != NULL) {\n"
        "        int isdir = e->d_type == DT_DIR;\n"
        "        if (e->d_type != DT_DIR && e->d_type != DT_REG) {\n"
        "            struct stat st;\n"
        "            isdir = stat(e->d_name, &st) == 0 && S_ISDIR(st.st_mode);\n"
        "        }\n"
        "    }\n"
        "}\n",
        encoding="utf-8")
    assert stat_before_type(good.read_text(encoding="utf-8")) == []
