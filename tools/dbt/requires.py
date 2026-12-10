"""
Manifest `requires:` — what an app needs from a board, and the warning dbt
prints when the board does not have it (ADR 045). Warn, never hide: nothing
here changes an exit code or skips an app.

dbt checks `psram` (board.yaml `board.psram_size_mb`), `keyboard` (the
`has_keyboard` of input_map.topology(), the derivation bspgen emits into the
kernel's topology) and capability tokens (the board.yaml key CAPABILITY_MAP
names). A token with no board key (`input`)
cannot be checked and dbt says so rather than passing it silently. `min_heap`
has no static board fact — the kernel measures free heap at boot into
/board.info — so only the launcher checks it.
"""

from __future__ import annotations

import sys
from pathlib import Path

from .capabilities import CAPABILITY_MAP, _nested_get
from .input_map import InputTopologyError, topology

try:
    import yaml as _yaml
except ImportError:
    _yaml = None

_BUILTIN_KEYS = ("psram", "min_heap", "keyboard")


def validate_requires(req) -> None:
    """Exit on a malformed `requires`; warn on a key dbt does not know (Q4)."""
    if req is None:
        return
    if not isinstance(req, dict):
        sys.exit("ERROR: manifest 'requires' must be a mapping "
                 "(e.g. requires: {psram: true})")

    psram = req.get("psram")
    if psram is not None and not isinstance(psram, bool):
        sys.exit("ERROR: manifest 'requires.psram' must be a boolean (true/false)")

    keyboard = req.get("keyboard")
    if keyboard is not None and not isinstance(keyboard, bool):
        sys.exit("ERROR: manifest 'requires.keyboard' must be a boolean (true/false)")

    min_heap = req.get("min_heap")
    if min_heap is not None and (isinstance(min_heap, bool)
                                 or not isinstance(min_heap, int)
                                 or not 0 <= min_heap <= 0xFFFFFFFF):
        sys.exit("ERROR: manifest 'requires.min_heap' must be a non-negative "
                 "32-bit integer (bytes)")

    for key, value in req.items():
        if key in _BUILTIN_KEYS:
            continue
        if key not in CAPABILITY_MAP:
            print(f"  WARNING: manifest 'requires' has unknown key '{key}' — "
                  f"known: {', '.join(_BUILTIN_KEYS + tuple(sorted(CAPABILITY_MAP)))}",
                  file=sys.stderr)
            continue
        if not isinstance(value, (bool, str)):
            sys.exit(f"ERROR: manifest 'requires.{key}' must be true/false or a "
                     f"driver name (e.g. {key}: <driver>)")
        if value is not False and not CAPABILITY_MAP[key].get("board_key"):
            print(f"  NOTE: manifest 'requires.{key}' is not checked by dbt — "
                  f"'{key}' has no board.yaml key to check it against",
                  file=sys.stderr)


def load_board_cfg(board: str, root: Path) -> dict:
    """Parse <root>/boards/<board>/board.yaml, or {} when it cannot be read."""
    path = Path(root) / "boards" / board / "board.yaml"
    if _yaml is None or not path.is_file():
        return {}
    with open(path, encoding="utf-8") as f:
        return _yaml.safe_load(f) or {}


def active_board(root: Path) -> str | None:
    board_file = Path(root) / ".duneos_board"
    if not board_file.is_file():
        return None
    lines = board_file.read_text(encoding="utf-8").strip().splitlines()
    return lines[0].strip() if lines else None


def _board_value(board_cfg: dict, keys: list[str]):
    v = _nested_get(board_cfg, keys)
    return v if v is not None else _nested_get(board_cfg.get("board", {}), keys)


def _board_has_keyboard(board_cfg: dict) -> bool | None:
    """None when the board's input topology cannot be derived: a fact dbt
    cannot see is not an incompatibility (ADR 045)."""
    board = board_cfg.get("board")
    if not isinstance(board, dict):
        board = board_cfg
    try:
        topo = topology(board)
    except InputTopologyError:
        return None
    return bool(topo and topo["has_keyboard"])


def unmet(manifest: dict, board_cfg: dict) -> list[str]:
    """The `requires` entries board_cfg does not satisfy, as short phrases."""
    req = manifest.get("requires")
    if not isinstance(req, dict):
        return []
    out: list[str] = []

    if req.get("psram") is True:
        mb = _board_value(board_cfg, ["psram_size_mb"]) or 0
        if not (isinstance(mb, (int, float)) and mb > 0):
            out.append("PSRAM (board has none)")

    if req.get("keyboard") is True and _board_has_keyboard(board_cfg) is False:
        out.append("keyboard (board has none)")

    for key, value in req.items():
        spec = CAPABILITY_MAP.get(key)
        if spec is None or value is False or not spec.get("board_key"):
            continue
        driver = _board_value(board_cfg, spec["board_key"])
        if not driver:
            out.append(f"{key} (board has none)")
        elif isinstance(value, str) and str(driver) != value:
            out.append(f"{key}: {value} (board has {driver})")
    return out


def warn_unmet(manifest: dict, board: str | None, board_cfg: dict) -> int:
    """Print one warning per unmet requirement. Returns how many it printed."""
    if not board or not board_cfg:
        return 0
    name = manifest.get("name", "?")
    problems = unmet(manifest, board_cfg)
    for p in problems:
        print(f"  ⚠ app '{name}' requires {p} on board '{board}' — "
              f"installed anyway (ADR 045)")
    return len(problems)
