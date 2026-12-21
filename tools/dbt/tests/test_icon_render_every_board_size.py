"""The icon renderer must accept every size the board facts can ask for.

PORT-P4-03 made `icon_sizes_for_screen(800, 480)` return [128, 80, 64] while the renderer
refused anything above 64 px, so `dbt system flash` for the Guition failed at the icon step.
Nothing here reads a built artefact: the renderer is built into tmp_path from the tracked
sources, and every size comes from the same function the flash image and the cache use.
"""

from pathlib import Path

import pytest
import yaml

from dbt import board_facts, icons

REPO_ROOT = Path(__file__).resolve().parents[3]
BOARDS = sorted((REPO_ROOT / "boards").glob("*/board.yaml"))


@pytest.fixture()
def renderer(tmp_path, monkeypatch):
    monkeypatch.setenv("DUNEOS_ICONRENDER_DIR", str(tmp_path / "iconrender"))
    return tmp_path


@pytest.mark.parametrize("yaml_path", BOARDS, ids=lambda p: p.parent.name)
def test_every_board_renders_the_sizes_it_displays(yaml_path, renderer):
    board = yaml.safe_load(yaml_path.read_text(encoding="utf-8"))["board"]
    sizes = board_facts.icon_sizes(board)
    if not sizes:
        pytest.skip("a board with no display renders nothing")
    written = icons.render_cache(renderer / "cache", yaml_path.parent.name, [], REPO_ROOT)
    assert len(written) == len(sizes) * len(icons.load_themes(REPO_ROOT)) * \
        len(icons.builtin_icons(REPO_ROOT))
    for path in written:
        assert path.stat().st_size > 16
    flash = icons.render_flash_icons(renderer / "flash", yaml_path.parent.name, REPO_ROOT)
    assert len(flash) == len(sizes)


def test_every_panel_height_a_board_could_have_renders(renderer):
    heights = range(40, 960)
    sizes = sorted({s for h in heights for s in board_facts.icon_sizes_for_screen(2 * h, h)})
    assert max(sizes) >= 128 and min(sizes) >= 16
    generic = [i for i in icons.builtin_icons(REPO_ROOT) if i.name == icons.GENERIC_ICON]
    jobs = [(icons.DEFAULT_THEME, s, i) for s in sizes for i in generic]
    written = icons.render_images(renderer / "all", jobs, REPO_ROOT)
    assert len(written) == len(sizes)
    for path in written:
        assert path.stat().st_size > 16
