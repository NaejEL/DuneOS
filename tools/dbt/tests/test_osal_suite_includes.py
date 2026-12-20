"""OSAL-05 AC3 — the conformance suite is backend-neutral: its sources include only
duneos/osal.h, the runner header and four standard headers, so the same file can run
against any backend. Read from the git index (LEG-38)."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SUITE_DIR = "tests/host"
SUITE_PREFIX = "osal_conformance_suite"
RUNNER_HEADER = f"{SUITE_DIR}/osal_conformance.h"
ALLOWED = frozenset({
    "duneos/osal.h", "osal_conformance.h",
    "stdint.h", "stdbool.h", "stddef.h", "string.h",
})
RUNNER_HEADER_ALLOWED = ALLOWED | {"errno.h"}
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode(errors="replace")


def suite_sources():
    return [p for p in git("ls-files", SUITE_DIR).split("\n")
            if p.startswith(f"{SUITE_DIR}/{SUITE_PREFIX}") and p.endswith(".c")]


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def foreign_includes(text, allowed=ALLOWED):
    return sorted(set(INCLUDE.findall(text)) - allowed)


def test_the_suite_exists_and_includes_only_the_allowed_headers():
    sources = suite_sources()
    assert sources, "no conformance suite source is tracked"
    for path in sources:
        assert foreign_includes(blob(path)) == [], path


def test_the_runner_header_includes_only_the_allowed_headers():
    assert git("ls-files", RUNNER_HEADER).strip() == RUNNER_HEADER
    assert foreign_includes(blob(RUNNER_HEADER), RUNNER_HEADER_ALLOWED) == []


def test_the_runner_header_may_not_widen_beyond_errno(tmp_path):
    source = tmp_path / "runner.h"
    source.write_text('#include <errno.h>\n#include <stdio.h>\n#include "duneos/osal.h"\n')
    assert foreign_includes(source.read_text(), RUNNER_HEADER_ALLOWED) == ["stdio.h"]


def test_a_foreign_include_is_caught(tmp_path):
    source = tmp_path / "suite.c"
    source.write_text('#include <stdio.h>\n#include "duneos/hal_time.h"\n'
                      '#include "duneos/osal.h"\n#include <string.h>\n')
    assert foreign_includes(source.read_text()) == ["duneos/hal_time.h", "stdio.h"]


def test_the_allowed_headers_pass(tmp_path):
    source = tmp_path / "suite.c"
    source.write_text('#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n'
                      '#include <string.h>\n#include "osal_conformance.h"\n'
                      '#include "duneos/osal.h"\n')
    assert foreign_includes(source.read_text()) == []
