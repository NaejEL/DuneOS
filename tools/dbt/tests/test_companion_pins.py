"""PORT-P4-10: the esp_hosted version written in four places stays one version.

The board's pinned companion version, the recipe that builds the slave, and the catalogue entry
(with the package it records) are one decision. Reads the git index (LEG-38).
"""

import copy
import subprocess
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import firmware
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))


def blob(path):
    sha = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path],
                         capture_output=True, check=True).stdout.decode().split()[1]
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
                          capture_output=True, check=True).stdout.decode()


def _inputs():
    board = yaml.safe_load(blob("boards/guition-jc4880p443c/board.yaml"))["board"]
    recipe = yaml.safe_load(blob("firmware/esp_hosted_slave_c6/recipe.yaml"))
    catalogue = {e["id"]: e for e in yaml.safe_load(blob("firmware/catalogue.yaml"))["images"]}
    entry = catalogue[board["companions"][0]["image"]]
    return board["companions"][0]["version"], str(recipe["version"]), entry


def test_the_four_places_agree():
    assert firmware.pin_problems(*_inputs()) == []


def test_a_board_version_change_alone_is_caught():
    board, recipe, entry = _inputs()
    assert firmware.pin_problems("2.12.0", recipe, entry)


def test_a_recipe_source_change_alone_is_caught():
    board, recipe, entry = _inputs()
    assert firmware.pin_problems(board, "2.11.6", entry)


def test_a_catalogue_host_component_change_alone_is_caught():
    board, recipe, entry = _inputs()
    other = copy.deepcopy(entry)
    other["host_components"]["espressif/esp_hosted"] = "2.10.0"
    assert firmware.pin_problems(board, recipe, other)
