"""The published wiki is product documentation, not a project journal.

A page MkDocs publishes speaks to someone who uses DuneOS or builds on it. It
carries no internal ticket ID, no phase number, no mention of a board run and no
link into the roadmap or the specs: those live in ROADMAP.md, specs/, the ADRs
and the CHANGELOG. Reads the git index, never the working tree (LEG-38).
"""

import fnmatch
import re
import subprocess
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

# SD-BUSY-01, LEG-37, POSIX-02, INPUT-03c: letters, then dash-separated words,
# then a number. UTF-8 and the like are standards, not tickets.
TICKET = re.compile(r"\b[A-Z][A-Z0-9]+(?:-[A-Z0-9]+)*-\d+[a-z]?\b")
SPEC_FILE = re.compile(r"\bSPEC-[\w-]+")
PHASE = re.compile(r"\bPhase \d")
BOARD_RUN = re.compile(r"\bboard runs?\b", re.IGNORECASE)
TRACKING_LINK = re.compile(r"ROADMAP|\bspecs/")

# The pages that sit beside the code are published too (tools/wiki).
BESIDE_THE_CODE = ("apps/", "sdk/")
GENERATED_PAGES = {"apps/index.md", "sdk-libraries/index.md"}

GENUINE_TERMS = {"UTF-8", "UTF-16", "UTF-32", "SHA-1", "SHA-256", "SHA-512",
                 "ISO-8859", "LGPL-3", "GPL-3", "AES-128", "AES-256", "RS-232",
                 "RS-485", "IEEE-754", "GCMP-256", "CCMP-256"}


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


@pytest.fixture(scope="module")
def index():
    out = {}
    for line in git("ls-files", "-s").splitlines():
        meta, _, path = line.partition("\t")
        out[path] = meta.split()[1]
    return out


def read_blob(index, path):
    return git("cat-file", "blob", index[path])


def excluded(relative, patterns):
    """mkdocs `exclude_docs` (gitignore syntax), the subset mkdocs.yml uses:
    `dir/`, a bare name or glob matched at any depth, and `/anchored`."""
    for pattern in patterns:
        anchored = pattern.startswith("/")
        pattern = pattern.lstrip("/")
        if pattern.endswith("/"):
            directory = pattern.rstrip("/")
            parts = relative.split("/")[:-1]
            if anchored:
                if parts[:1] == [directory]:
                    return True
            elif directory in parts:
                return True
            continue
        if anchored:
            if fnmatch.fnmatch(relative, pattern):
                return True
        elif any(fnmatch.fnmatch("/".join(relative.split("/")[i:]), pattern)
                 for i in range(relative.count("/") + 1)):
            return True
    return False


def published_pages(index):
    config = yaml.safe_load(
        re.sub(r"!!python/name:\S+", "''", read_blob(index, "mkdocs.yml")))
    patterns = [p.strip() for p in config["exclude_docs"].splitlines()
                if p.strip() and not p.strip().startswith("#")]
    return sorted(
        path for path in index
        if path.endswith(".md") and (
            (path.startswith("docs/") and not excluded(path[len("docs/"):], patterns))
            or path.startswith(BESIDE_THE_CODE)))


def problems(text):
    found = []
    for rx, label in ((TICKET, "ticket ID"), (SPEC_FILE, "spec name"),
                      (PHASE, "phase number"), (BOARD_RUN, "board run"),
                      (TRACKING_LINK, "roadmap or specs reference")):
        for m in rx.finditer(text):
            if not any(m.group(0).startswith(t) for t in GENUINE_TERMS):
                line = text.count("\n", 0, m.start()) + 1
                found.append(f"line {line}: {label} {m.group(0)!r}")
    return found


def test_the_published_set_is_the_wiki_and_not_the_records(index):
    pages = published_pages(index)
    assert "docs/index.md" in pages
    assert "docs/user/deploying.md" in pages
    assert "docs/dev/kernel-internals.md" in pages
    assert "apps/system/bin/i2cget/README.md" in pages
    assert "sdk/display/README.md" in pages
    assert not [p for p in pages if p.startswith("docs/adr/")]
    assert "docs/testing.md" not in pages
    assert len(pages) >= 30


def test_published_pages_carry_no_internal_ids_or_tracking(index):
    report = []
    for page in published_pages(index):
        report += [f"{page}: {p}" for p in problems(read_blob(index, page))]
    assert not report, (
        "internal tracking in a published page; say what the feature does, "
        "and keep IDs in ROADMAP.md, specs/, the ADRs and the CHANGELOG:\n"
        + "\n".join(report))


def test_every_nav_entry_is_a_published_page(index):
    pages = set(published_pages(index))
    nav = read_blob(index, "mkdocs.yml").split("\nnav:", 1)[1]
    for target in re.findall(r":\s+(\S+\.md)\s*$", nav, re.MULTILINE):
        if target not in GENERATED_PAGES:
            assert f"docs/{target}" in pages, target


@pytest.mark.parametrize("text", [
    "SD-BUSY-01 made MTP the default",
    "fixed by LEG-37",
    "see POSIX-02",
    "INPUT-03c reversed that",
    "Phase 24.7 added it",
    "the board run passed",
    "details in [the roadmap](ROADMAP.md)",
    "see specs/SPEC-foo.md",
    "per SPEC-leg-27",
])
def test_the_guard_can_fail(text):
    assert problems(text)


@pytest.mark.parametrize("text", [
    "file names are UTF-8 bytes, converted to UTF-16",
    "the ESP32-S3 and the CC1101 on an ST7789 panel",
    "SHA-256 of every file; ISO-8859-1 text; LGPL-3.0",
    "ADR 059 records the design decision",
    "a PSRAM board; the T-Embed runs usb_shell",
])
def test_the_guard_does_not_flag_genuine_terms(text):
    assert not problems(text)
