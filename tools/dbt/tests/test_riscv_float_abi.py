"""No `float` crosses the app/kernel boundary by value (PORT-P4-01 AC9, ADR 072).

ESP-IDF builds the ESP32-P4 kernel with `-mabi=ilp32f` (single-precision floats in the FP
registers) while apps are soft-float `ilp32` (tools/dbt/constants.py). A `float` passed or
returned by value through the function-pointer table would be read from the wrong place on
one side: corrupted silently, with no loader error. `double` and pointers are unaffected
(under ilp32f a double travels in integer registers like under ilp32).

The scan reads the sources: the exported names come from the `SYM(...)` rows of symbols.c, and
each one's declaration or definition is looked up in the kernel and SDK headers and sources.
Names declared nowhere in the tree (libc, lwIP) are not this repository's prototypes.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SYMBOLS_C = REPO_ROOT / "kernel" / "duneos_kernel" / "src" / "symbols.c"
API_H = REPO_ROOT / "kernel" / "duneos_kernel" / "include" / "duneos" / "api.h"
SEARCH = ("kernel", "libdune", "lib")

SYM_ROW = re.compile(r'^\s*SYM(?:_P)?\(\s*"[^"]+"\s*,\s*(\w+)', re.M)
FLOAT = re.compile(r"\bfloat\b")


def _strip(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return "\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#"))


def exported_symbols(symbols_text):
    return sorted(set(SYM_ROW.findall(_strip_keep_rows(symbols_text))))


def _strip_keep_rows(text):
    return re.sub(r"/\*.*?\*/", " ", text, flags=re.S)


def float_in_prototypes(name, sources):
    """The texts (return type plus parameter list) of `name` that mention `float`."""
    # The return type is what follows the last ';', '{' or '}' before the name,
    # found by a backward scan: a lazy prefix group in the pattern made the search
    # quadratic in the source size (over 15 minutes on the kernel tree).
    pattern = re.compile(r"\b" + re.escape(name) + r"\s*\(([^;{}]*?)\)\s*[;{]")
    hits = []
    for text in sources:
        if name not in text:
            continue
        for m in pattern.finditer(text):
            start = max(text.rfind(c, 0, m.start()) for c in ";{}") + 1
            decl = (text[start:m.start()] + "(" + m.group(1) + ")").strip()
            if FLOAT.search(decl):
                hits.append(decl)
    return hits


def api_table_floats(api_text):
    """`float` anywhere in api.h, which holds duneos_api_t and the sub-tables it points to."""
    return FLOAT.findall(_strip(api_text))


def _tree_sources():
    texts = []
    for top in SEARCH:
        for path in (REPO_ROOT / top).rglob("*"):
            if path.suffix in (".c", ".h") and "third_party" not in path.parts:
                texts.append(_strip(path.read_text(encoding="utf-8", errors="replace")))
    return texts


def test_no_exported_function_takes_or_returns_float_by_value():
    sources = _tree_sources()
    names = exported_symbols(SYMBOLS_C.read_text(encoding="utf-8"))
    assert len(names) > 100
    bad = {n: float_in_prototypes(n, sources) for n in names}
    assert {n: h for n, h in bad.items() if h} == {}


def test_the_api_table_has_no_float_member():
    assert api_table_floats(API_H.read_text(encoding="utf-8")) == []


def test_the_scan_sees_a_float_parameter_and_a_float_return():
    sources = ["int scale(float x, int n);", "float mix(int a) { return 0; }",
               "static double fine(double d);"]
    assert float_in_prototypes("scale", [_strip(s) for s in sources]) != []
    assert float_in_prototypes("mix", [_strip(s) for s in sources]) != []
    assert float_in_prototypes("fine", [_strip(s) for s in sources]) == []


def test_the_scan_sees_a_float_member_of_the_table():
    src = "typedef struct { int (*a)(void); float (*b)(int); } duneos_api_t; /* no float here */"
    assert api_table_floats(src) == ["float"]
