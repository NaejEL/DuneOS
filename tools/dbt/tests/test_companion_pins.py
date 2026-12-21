"""PORT-P4-10: the esp_hosted version written in five places stays one version.

The host component the kernel links, the board's pinned companion version, the recipe that
builds the slave, and the catalogue entry (with the host version it records) are one decision;
bumping any alone ships a slave the host does not know. Reads the git index (LEG-38).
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
    comp = yaml.safe_load(blob("platform/esp_idf/duneos_hosted/idf_component.yml"))
    host = comp["dependencies"]["espressif/esp_hosted"]["version"].lstrip("=")
    board = yaml.safe_load(blob("boards/guition-jc4880p443c/board.yaml"))["board"]
    recipe = yaml.safe_load(blob("firmware/esp_hosted_slave_c6/recipe.yaml"))
    catalogue = {e["id"]: e for e in yaml.safe_load(blob("firmware/catalogue.yaml"))["images"]}
    entry = catalogue[board["companions"][0]["image"]]
    return host, board["companions"][0]["version"], str(recipe["version"]), entry


def test_the_five_places_agree():
    assert firmware.pin_problems(*_inputs()) == []


def test_a_host_pin_bump_alone_is_caught():
    host, board, recipe, entry = _inputs()
    assert firmware.pin_problems("2.11.8", board, recipe, entry)


def test_a_board_version_change_alone_is_caught():
    host, board, recipe, entry = _inputs()
    assert firmware.pin_problems(host, "2.12.0", recipe, entry)


def test_a_recipe_source_change_alone_is_caught():
    host, board, recipe, entry = _inputs()
    assert firmware.pin_problems(host, board, "2.11.6", entry)


def test_a_catalogue_host_component_change_alone_is_caught():
    host, board, recipe, entry = _inputs()
    other = copy.deepcopy(entry)
    other["host_components"]["espressif/esp_hosted"] = "2.10.0"
    assert firmware.pin_problems(host, board, recipe, other)
