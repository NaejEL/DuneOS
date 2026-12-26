"""Fixtures for the bspgen tests. The read guard lives in the root conftest.py."""

import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope="session", autouse=True)
def icon_renderer_dir(tmp_path_factory):
    """The `iconrender` host binary is built once per run, under a temp dir, never
    into the repo's gitignored build/."""
    path = tmp_path_factory.mktemp("iconrender")
    previous = os.environ.get("DUNEOS_ICONRENDER_DIR")
    os.environ["DUNEOS_ICONRENDER_DIR"] = str(path)
    yield path
    if previous is None:
        os.environ.pop("DUNEOS_ICONRENDER_DIR", None)
    else:
        os.environ["DUNEOS_ICONRENDER_DIR"] = previous


@pytest.fixture(scope="session")
def regenerated_root(tmp_path_factory):
    """A stand-in repo root, bspgen re-run over every tracked board.yaml."""
    root = tmp_path_factory.mktemp("regenerated")
    shutil.copyfile(REPO_ROOT / "sdkconfig.defaults", root / "sdkconfig.defaults")
    for yaml_path in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        dest = root / "boards" / yaml_path.parent.name
        dest.mkdir(parents=True)
        proc = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"),
             str(yaml_path), "--out", str(dest / "board_config.h")],
            capture_output=True)
        if proc.returncode != 0:
            raise RuntimeError(f"bspgen rejected {yaml_path}:\n"
                               f"{proc.stderr.decode(errors='replace')}")
        policy = yaml_path.parent / "gpio_policy.h"
        if policy.is_file():
            shutil.copyfile(policy, dest / "gpio_policy.h")
    return root


@pytest.fixture(scope="session", autouse=True)
def no_developer_idf_marker(tmp_path_factory):
    """The compiler lookup starts from the selected ESP-IDF, which `.duneos_idf` names: a
    gitignored file no test may depend on. Tests that need a tree build one."""
    tools = str(REPO_ROOT / "tools")
    if tools not in sys.path:
        sys.path.insert(0, tools)
    from dbt.toolchain import _esp_idf_env
    patch = pytest.MonkeyPatch()
    patch.setattr(_esp_idf_env, "_IDF_FILE", tmp_path_factory.mktemp("idf") / ".duneos_idf")
    yield
    patch.undo()


@pytest.fixture(autouse=True)
def private_shell_lock_dir(monkeypatch, tmp_path_factory):
    """`dbt shell` flocks one file per board in LOCK_DIR; a test must never take the
    lock of a board a real session may be holding."""
    tools = str(REPO_ROOT / "tools")
    if tools not in sys.path:
        sys.path.insert(0, tools)
    from dbt import shell
    monkeypatch.setattr(shell, "LOCK_DIR", tmp_path_factory.mktemp("shell-locks"))
