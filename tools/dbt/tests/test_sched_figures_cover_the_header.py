"""SCHED-01: the lock-hold figures measure every public call of the scheduler core.

`tests/host/sched/figures/calls.txt` names, for every function `lib/sched/include/duneos/dsched.h` declares, the
profile label that measures it (or why it is exempt). A call added to the header and not to the list fails here, so a
new call cannot take the lock for longer than the limit without anybody measuring it; figures.py fails the other
way, a label the list names that the profile does not run.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
HEADER = "lib/sched/include/duneos/dsched.h"
CALLS = "tests/host/sched/figures/calls.txt"
KINDS = {"measured", "unlocked", "exempt"}

DECL = re.compile(r"^(?!typedef)[A-Za-z_][\w \*]*?\b(dsched_\w+)\s*\([^;{}]*\)\s*(?:__attribute__\(\(\w+\)\))?\s*;", re.M)


def _index(path: str) -> str:
    entry = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", path],
                           capture_output=True, text=True, check=True).stdout.split()
    assert entry, f"{path} is not in the git index"
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", entry[1]],
                          capture_output=True, text=True, check=True).stdout


def header_functions(text: str) -> set[str]:
    stripped = re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)
    return set(DECL.findall(stripped))


def listed(text: str) -> dict[str, tuple[str, str]]:
    rows = {}
    for line in text.splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            fn, kind, what = [x.strip() for x in line.split("|", 2)]
            rows[fn] = (kind, what)
    return rows


def test_the_header_declares_the_calls_the_parser_expects():
    names = header_functions(_index(HEADER))
    assert {"dsched_sem_take", "dsched_on_timer", "dsched_evgrp_deinit", "dsched_queue_send"} <= names
    assert len(names) > 40


def test_every_public_call_is_in_the_list_of_measured_calls():
    names = header_functions(_index(HEADER))
    rows = listed(_index(CALLS))
    assert sorted(names - rows.keys()) == [], "declared and measured by nobody"
    assert sorted(rows.keys() - names) == [], "listed and no longer declared"


def test_every_row_of_the_list_says_how_it_is_measured_or_why_not():
    for fn, (kind, what) in listed(_index(CALLS)).items():
        assert kind in KINDS, fn
        assert what, fn


def test_a_call_added_to_the_header_and_not_to_the_list_is_found():
    text = _index(HEADER) + "\nint dsched_brand_new_call(int x);\n"
    assert "dsched_brand_new_call" in header_functions(text) - listed(_index(CALLS)).keys()
