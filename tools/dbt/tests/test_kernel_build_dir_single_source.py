"""DBT-BUILDDIR-01 — nothing but tools/dbt/builddir.py spells a kernel build path.

A consumer that hardcodes `build/` or `build-<board>` silently reconfigures the
legacy directory (and, on a board switch, trips its FATAL_ERROR). The scanner is
one function so the negative case proves the same code that gates the tree.
"""

import ast
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DBT_DIR = REPO_ROOT / "tools" / "dbt"
sys.path.insert(0, str(REPO_ROOT / "tools"))

KERNEL_OUTPUTS = {"duneos.bin", "duneos.elf", "duneos.map", "flash_args",
                  "flasher_args.json", "sysbin.bin", "bootloader"}


def _name(node) -> str | None:
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        return node.attr
    return None


def _div_chain(node) -> list:
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div):
        return _div_chain(node.left) + _div_chain(node.right)
    return [node]


def _constant(node) -> str | None:
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value
    return None


def _consecutive(parts: list) -> bool:
    for a, b in zip(parts, parts[1:]):
        if _constant(a) == "build" and _constant(b) in KERNEL_OUTPUTS:
            return True
    return False


def scan(source: str) -> list:
    """Every spelling of a kernel build path in `source`, as (line, reason)."""
    hits = []
    tree = ast.parse(source)
    for node in ast.walk(tree):
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div):
            parts = _div_chain(node)
            if _name(parts[0]) == "DUNEOS_ROOT" and _constant(parts[1]) == "sdkconfig":
                hits.append((node.lineno, "DUNEOS_ROOT / 'sdkconfig'"))
            if _consecutive(parts):
                hits.append((node.lineno, "'build' joined with a kernel output"))
        elif isinstance(node, ast.Call):
            if _consecutive(node.args):
                hits.append((node.lineno, "'build' joined with a kernel output"))
        elif isinstance(node, ast.JoinedStr):
            first = node.values[0] if node.values else None
            if _constant(first) is not None and _constant(first).startswith("build-"):
                hits.append((node.lineno, "f-string starting with 'build-'"))
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            if node.value.startswith("build-"):
                hits.append((node.lineno, "literal starting with 'build-'"))
    return hits


def test_only_the_helper_spells_a_kernel_build_path():
    offenders = []
    for path in sorted(DBT_DIR.rglob("*.py")):
        rel = path.relative_to(DBT_DIR)
        if rel.parts[0] == "tests" or rel.as_posix() == "builddir.py":
            continue
        for line, reason in scan(path.read_text(encoding="utf-8")):
            offenders.append(f"{rel}:{line}: {reason}")
    assert not offenders, "\n".join(offenders)


def test_the_scanner_catches_a_hardcoded_legacy_path(tmp_path):
    seeded = tmp_path / "consumer.py"
    seeded.write_text('img = DUNEOS_ROOT / "build" / "duneos.bin"\n'
                      'cfg = DUNEOS_ROOT / "sdkconfig"\n'
                      'old = Path(root, "build", "flash_args")\n'
                      'one = f"build-{board}"\n'
                      'two = "build-psram-exec"\n', encoding="utf-8")
    reasons = [r for _, r in scan(seeded.read_text(encoding="utf-8"))]
    assert len(reasons) >= 5
    assert "DUNEOS_ROOT / 'sdkconfig'" in reasons
    assert reasons.count("'build' joined with a kernel output") >= 2


def test_the_scanner_leaves_app_and_release_build_paths_alone():
    ok = ('elf = app_dir / "build" / "app.elf"\n'
          'out = DUNEOS_ROOT / "build" / "release"\n'
          'x = "--build-only"\n')
    assert scan(ok) == []
