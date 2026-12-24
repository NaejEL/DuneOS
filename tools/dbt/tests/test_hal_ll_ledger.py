"""HAL-LL-01 AC1/AC3 — the ledger's figures each carry a source, a date and a commit.

A row of `project/hal-ll-ledger.md` under a "Figures" heading is `| name | flash | DRAM | IRAM |
source | date | commit |`. A figure is a number or `not measured`; a measured row names `map` or
`measured`, an ISO date and a commit. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
LEDGER = "project/hal-ll-ledger.md"
BOARDS = ("CardPuter", "T-Embed", "M5Stack Core", "Guition")


def ledger_text() -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{LEDGER}"],
                          capture_output=True, check=True).stdout.decode()


def figure_rows(text: str):
    """(heading, cells) of the data rows of every table under a heading containing 'Figures'."""
    heading = None
    for line in text.splitlines():
        if line.startswith("#"):
            heading = line
            continue
        if heading and "Figures" in heading and line.startswith("| `"):
            yield heading, [c.strip() for c in line.strip().strip("|").split("|")]


def problems(text: str) -> list[str]:
    out = []
    for heading, cells in figure_rows(text):
        name, figs, rest = cells[0], cells[1:4], cells[4:]
        if len(cells) != 7:
            out.append(f"{name}: {len(cells)} cells, want 7")
            continue
        if not all(re.fullmatch(r"\d+|not measured", f) for f in figs):
            out.append(f"{name}: a figure is neither a number nor `not measured`")
        if all(f == "not measured" for f in figs):
            continue
        source, date, commit = rest
        if source not in ("map", "measured"):
            out.append(f"{name}: source {source!r}")
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", date):
            out.append(f"{name}: date {date!r}")
        if not re.fullmatch(r"`?[0-9a-f]{7,40}`?", commit):
            out.append(f"{name}: commit {commit!r}")
    return out


def test_a_figure_without_source_date_or_commit_is_named():
    good = "## Figures: X\n\n| `a.c` | 1 | 2 | 3 | map | 2026-12-24 | abcdef1 |\n"
    assert problems(good) == []
    bad = good + "| `b.c` | 1 | 2 | 3 | guess | 2026-12-24 | abcdef1 |\n| `c.c` | 1 | x | 3 | map | 2026 | zz |\n"
    assert len(problems(bad)) == 4
    missing = "## Figures: X\n\n| `d.c` | not measured | not measured | not measured | - | - | - |\n"
    assert problems(missing) == []


def test_the_ledger_figures_are_sourced():
    assert problems(ledger_text()) == []


def test_the_ledger_covers_the_four_boards_and_answers_the_ledc_question():
    text = ledger_text()
    for board in BOARDS:
        assert re.search(rf"^## Figures: .*{re.escape(board)}", text, re.M), board
    assert re.search(r"LEDC driver is not in the T-Embed and Core images", text)
