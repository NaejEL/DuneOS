"""LAUNCHER-03 — the launcher core stays front-end-neutral and is compiled only
into the carousel front.

Reads the tracked files from the git index (LEG-38), never a build artefact; the
counter-examples that prove a check can fail are built under tmp_path.

  - a core file includes no display, ui or input-translation header and names no
    gfx_, ui_carousel, ui_icon_cache, ui_wallpaper or UI_ICON_SIZES identifier;
  - the core directory carries no duneos.yaml, so dbt never builds it as an app;
  - the catalogue functions are defined under the core only, and no app other
    than the carousel front names the core.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

CORE_DIR = "apps/user/launcher_core"
FRONT_DIR = "apps/user/launcher"

_FORBIDDEN_INCLUDE = re.compile(
    r'#\s*include\s*[<"]duneos/(?:gfx|gfx_blend|disp|ui\w*|input)\.h[>"]')
_FORBIDDEN_NAME = re.compile(
    r"\b(?:gfx_\w*|ui_carousel\w*|ui_icon_cache\w*|ui_wallpaper\w*|UI_ICON_SIZES)\b")
_BLOCK_COMMENTS = re.compile(r"/\*.*?\*/", re.S)
_LINE_COMMENTS = re.compile(r"//[^\n]*")
_CATALOGUE_DEFINITION = re.compile(
    r"^(?:void|int|const char \*)\s*lm_(?:scan|build|app_path|cat_label|cat_icon_name)\(",
    re.M)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


TEXT_SUFFIXES = (".c", ".h", ".yaml")


def _tracked(prefix: str) -> dict[str, str]:
    """path -> text of every tracked source or manifest under prefix, from the index."""
    out = {}
    for path in _git("ls-files", "--", prefix).split():
        if not path.endswith(TEXT_SUFFIXES):
            continue
        sha = _git("ls-files", "-s", "--", path).split()[1]
        out[path] = _git("cat-file", "blob", sha)
    return out


def _code(text: str) -> str:
    return _LINE_COMMENTS.sub("", _BLOCK_COMMENTS.sub("", text))


def _violations(files: dict[str, str]) -> list[str]:
    found = []
    for path, text in sorted(files.items()):
        if not path.endswith((".c", ".h")):
            continue
        code = _code(text)
        found += [f"{path}: {m}" for m in _FORBIDDEN_INCLUDE.findall(code)]
        found += [f"{path}: {m}" for m in _FORBIDDEN_NAME.findall(code)]
    return found


def test_the_core_is_tracked_and_has_sources():
    files = _tracked(CORE_DIR)
    assert any(p.endswith(".c") for p in files)
    assert any(p.endswith("launcher_core.h") for p in files)


def test_no_core_file_reaches_for_a_display_or_a_ui():
    assert _violations(_tracked(CORE_DIR)) == []


def test_a_core_that_includes_gfx_or_names_the_carousel_is_caught(tmp_path):
    core = tmp_path / "launcher_core"
    core.mkdir()
    (core / "bad.c").write_text(
        '#include "duneos/gfx.h"\n#include <duneos/ui_themes.h>\n'
        'static int n = UI_ICON_SIZES;\nvoid f(void) { ui_carousel_init(0); gfx_close(0); }\n')
    (core / "fine.c").write_text(
        '#include "duneos/input_ioctl.h"\n/* gfx_open is a front\'s */\nint ok;\n')
    files = {str(p.relative_to(tmp_path)): p.read_text() for p in core.rglob("*.c")}
    found = _violations(files)
    assert any("duneos/gfx.h" in v for v in found)
    assert any("duneos/ui_themes.h" in v for v in found)
    assert any("UI_ICON_SIZES" in v for v in found)
    assert any("ui_carousel_init" in v for v in found)
    assert any("gfx_close" in v for v in found)
    assert not any("fine.c" in v for v in found)


def test_the_core_is_never_built_as_an_app():
    listed = _git("ls-files", "--", CORE_DIR).split()
    assert listed
    assert not any(Path(p).name == "duneos.yaml" for p in listed)


def test_the_catalogue_functions_are_defined_in_the_core_only():
    defined_in = set()
    for path, text in _tracked("apps/user").items():
        if path.endswith(".c") and _CATALOGUE_DEFINITION.search(_code(text)):
            defined_in.add(str(Path(path).parent))
    assert defined_in == {CORE_DIR}


def test_only_the_carousel_front_names_the_core():
    namers = set()
    for path, text in _tracked("apps").items():
        if path.startswith(CORE_DIR + "/"):
            continue
        if "launcher_core" in text:
            namers.add(str(Path(path).parent))
    assert namers == {FRONT_DIR}
