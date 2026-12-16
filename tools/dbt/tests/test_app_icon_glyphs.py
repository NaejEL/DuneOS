"""ICONS-04 — every app has its own glyph.

An app icon must not equal a category glyph, and two apps must not share one.
ICONS-02 shipped byte-identical copies of the category glyphs, so the launcher
showed the category icon for every app. Reads the git index only (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

# Pairs of app icon paths that deliberately share a glyph. Empty on purpose.
ALLOWED_SHARES: set[frozenset[str]] = set()

D_ATTR = re.compile(r'\sd="([^"]*)"')


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def index_files(pattern):
    return {p: blob(p) for p in git("ls-files", "--", pattern).split()}


def glyph_key(svg):
    return tuple(" ".join(d.split()) for d in D_ATTR.findall(svg))


def check_glyphs(apps, categories):
    """Error messages for app icons equal to a category or to each other.
    apps and categories map path -> SVG text."""
    errors = []
    cat_keys = {p: glyph_key(t) for p, t in categories.items()}
    app_keys = {p: glyph_key(t) for p, t in apps.items()}
    for path, key in sorted(app_keys.items()):
        for cat_path, cat_key in sorted(cat_keys.items()):
            if key == cat_key:
                errors.append(f"{path} equals the category glyph {cat_path}")
    paths = sorted(app_keys)
    for i, a in enumerate(paths):
        for b in paths[i + 1:]:
            if app_keys[a] == app_keys[b] and frozenset((a, b)) not in ALLOWED_SHARES:
                errors.append(f"{a} and {b} share the same glyph")
    return errors


def test_allowlist_is_empty():
    assert ALLOWED_SHARES == set()


def test_every_tracked_app_icon_is_distinct():
    apps = index_files("apps/**/icon.svg")
    categories = index_files("apps/user/launcher/icons/cat_*.svg")
    assert len(apps) >= 20
    assert len(categories) == 7
    assert all(glyph_key(t) for t in {**apps, **categories}.values())
    assert check_glyphs(apps, categories) == []


def _svg(*ds):
    body = "".join(f'<path fill="cat" d="{d}"/>' for d in ds)
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">{body}</svg>'


@pytest.mark.parametrize("case", ["app_equals_category", "apps_equal_each_other",
                                  "reformatted_copy"])
def test_synthetic_failures_are_detected(case):
    categories = {"cat/cat_a.svg": _svg("M1 1H5V5Z")}
    apps = {"apps/a/icon.svg": _svg("M2 2H6V6Z"), "apps/b/icon.svg": _svg("M3 3H7V7Z")}
    if case == "app_equals_category":
        apps["apps/c/icon.svg"] = _svg("M1 1H5V5Z")
        expected = ["apps/c/icon.svg", "cat/cat_a.svg"]
    elif case == "apps_equal_each_other":
        apps["apps/c/icon.svg"] = apps["apps/a/icon.svg"]
        expected = ["apps/a/icon.svg", "apps/c/icon.svg"]
    else:
        apps["apps/c/icon.svg"] = _svg("M1   1H5\nV5Z")
        expected = ["apps/c/icon.svg", "cat/cat_a.svg"]
    errors = check_glyphs(apps, categories)
    assert len(errors) == 1
    assert all(path in errors[0] for path in expected)


def test_synthetic_clean_set_passes():
    categories = {"cat/cat_a.svg": _svg("M1 1H5V5Z")}
    apps = {"apps/a/icon.svg": _svg("M2 2H6V6Z"), "apps/b/icon.svg": _svg("M3 3H7V7Z")}
    assert check_glyphs(apps, categories) == []
