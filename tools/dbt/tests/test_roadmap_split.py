"""ROADMAP-SPLIT-01: the roadmap stays split below the tracked-file size bound.

Reads the git index only (LEG-38): `git add` before running it.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

# Early warning, well under MAX_TRACKED_BYTES (256 KiB) of the size gate: a file
# reaching it is split before a branch turns red.
EARLY_WARNING_BYTES = 160 * 1024

LINK = re.compile(r"\]\((project/roadmap/[^)#\s]+)")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode("utf-8")


def indexed(*pathspecs):
    paths = {}
    for line in git("ls-files", "-s", "--", *pathspecs).splitlines():
        meta, path = line.split("\t", 1)
        paths[path] = meta.split()[1]
    return paths


def roadmap_sizes():
    sizes = {}
    for path, sha in indexed("ROADMAP.md", "project/roadmap/*.md").items():
        sizes[path] = int(git("cat-file", "-s", sha))
    return sizes


def over_bound(sizes):
    return {p: n for p, n in sizes.items() if n > EARLY_WARNING_BYTES}


def test_no_roadmap_file_reaches_the_early_warning_bound():
    sizes = roadmap_sizes()
    assert "ROADMAP.md" in sizes and len(sizes) > 1
    assert not over_bound(sizes), (
        f"a roadmap file passed {EARLY_WARNING_BYTES} B: split it "
        f"(project/roadmap/): {over_bound(sizes)}")


def test_every_roadmap_link_names_a_file_in_the_index():
    present = set(indexed("project/roadmap/*.md"))
    text = git("cat-file", "blob", indexed("ROADMAP.md")["ROADMAP.md"])
    targets = set(LINK.findall(text))
    assert targets, "ROADMAP.md links no project/roadmap/ file: the stubs are gone"
    assert not targets - present, f"links to files absent from the index: {sorted(targets - present)}"


def test_the_size_check_fails_on_an_oversized_copy(tmp_path):
    big = tmp_path / "ROADMAP.md"
    big.write_bytes(b"x" * (EARLY_WARNING_BYTES + 1))
    ok = tmp_path / "apps.md"
    ok.write_bytes(b"x" * EARLY_WARNING_BYTES)
    sizes = {p.name: p.stat().st_size for p in (big, ok)}
    assert over_bound(sizes) == {"ROADMAP.md": EARLY_WARNING_BYTES + 1}
