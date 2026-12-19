"""Shared by the icon-cache tests: a stand-in repo root that can render icons."""

from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

_LINKED = ("sdk/ui/include/duneos/ui_themes_table.h", "sdk/ui/include/duneos/ui_themes.h",
           "sdk/image/include/duneos/icon_pack.h",
           "apps/user/launcher/icons",
           "assets/icons/application.svg", "tools/iconproto", "third_party/nanosvg")


def link_icon_sources(root: Path) -> None:
    """Link in the tracked theme table, the category and generic SVGs, the
    renderer sources and nanosvg, so `dbt.icons` works against `root`."""
    for rel in _LINKED:
        dest = root / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        if not dest.exists():
            dest.symlink_to(REPO_ROOT / rel)


def write_board(root: Path, name: str, height: int | None) -> None:
    """A board.yaml with a panel `height` px high (no display when None)."""
    board = root / "boards" / name
    board.mkdir(parents=True, exist_ok=True)
    text = f"board:\n  name: {name}\n"
    if height is not None:
        text += f"  display:\n    width: 240\n    height: {height}\n"
    (board / "board.yaml").write_text(text)
