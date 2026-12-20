"""OSAL-05 AC1/AC2 — the clauses of ADR 050's "OSAL-05: the backend contract" and the
conformance suite stay in step.

A clause with no test naming it, a test naming a clause the ADR does not have, and a
clause `osal.h` never cites each fail. The ADR, the suite and the header are read from
the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
ADR = "docs/adr/050-osal-boundary.md"
SUITE = "tests/host/osal_conformance_suite.c"
HEADER = "kernel/duneos_kernel/include/duneos/osal.h"
SECTION = "## Addendum — OSAL-05: the backend contract"

CLAUSE = re.compile(r"^- \*\*(C\d+) — ", re.MULTILINE)
TEST = re.compile(r"^OSAL_TEST\(\s*(C\d+)\s*,\s*(portable|scheduler)\s*,\s*(\w+)\s*\)",
                  re.MULTILINE)
CITE = re.compile(r"\[(C\d+(?:,\s*C\d+)*)\]")


def blob(path):
    entry = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                           capture_output=True, check=True).stdout.decode().split()
    assert entry, f"{path} is not tracked"
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", entry[1]],
                          capture_output=True, check=True).stdout.decode()


def clauses(adr_text):
    start = adr_text.index(SECTION)
    end = adr_text.find("\n## ", start + 1)
    return CLAUSE.findall(adr_text[start:end if end != -1 else len(adr_text)])


def suite_clauses(suite_text):
    return [m.group(1) for m in TEST.finditer(suite_text)]


def problems(adr_text, suite_text):
    declared = set(clauses(adr_text))
    named = set(suite_clauses(suite_text))
    out = [f"{c} has no test" for c in sorted(declared - named)]
    out += [f"a test names unknown clause {c}" for c in sorted(named - declared)]
    return out


def cited(header_text):
    return {c.strip() for group in CITE.findall(header_text) for c in group.split(",")}


def test_every_clause_has_a_test_and_every_test_a_clause():
    assert problems(blob(ADR), blob(SUITE)) == []


def test_the_adr_has_the_clauses_the_spec_names():
    found = clauses(blob(ADR))
    assert found == [f"C{i}" for i in range(1, len(found) + 1)]
    assert len(found) >= 18


def test_osal_h_cites_every_clause():
    missing = sorted(set(clauses(blob(ADR))) - cited(blob(HEADER)))
    assert missing == []


def test_a_clause_without_a_test_fails():
    adr = f"{SECTION}\n\n- **C1 — A.** x\n- **C2 — B.** y\n"
    suite = "OSAL_TEST(C1, portable, one)\n{\n}\n"
    assert problems(adr, suite) == ["C2 has no test"]


def test_a_test_of_an_unknown_clause_fails():
    adr = f"{SECTION}\n\n- **C1 — A.** x\n"
    suite = "OSAL_TEST(C1, portable, one)\n{\n}\nOSAL_TEST(C9, scheduler, two)\n{\n}\n"
    assert problems(adr, suite) == ["a test names unknown clause C9"]


def test_clauses_after_the_section_are_not_counted():
    adr = f"{SECTION}\n\n- **C1 — A.** x\n\n## Next\n\n- **C2 — B.** y\n"
    assert clauses(adr) == ["C1"]


def test_a_clause_missing_from_the_header_is_seen():
    assert cited("/* a [C1, C3] and [C2] */") == {"C1", "C2", "C3"}
