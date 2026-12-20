"""NET-CORE-01 (AC23): the `net` and `eth` marker capabilities, next to `wifi`.

`net` is true when the board has any link behind the kernel's interface layer: `wifi: true` or a
non-empty `network:` list. `eth` is true on a `network:` list alone. `wifi` is unchanged. The board
files are written into tmp_path and read back through the loader the build uses (LEG-38: nothing
here reads a file of the working tree).
"""

import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import capabilities, requires  # noqa: E402

SDK = REPO_ROOT / "sdk"

HEAD = "board:\n  name: fixture\n  cpu: esp32s3\n"
WIFI = "  wifi: true\n"
NETWORK = "  network:\n    - type: lan8720\n      phy_addr: 0\n"

BOARDS = {
    "wifi-only": (HEAD + WIFI, {"net": True, "eth": False, "wifi": True}),
    "network-only": (HEAD + NETWORK, {"net": True, "eth": True, "wifi": False}),
    "both": (HEAD + WIFI + NETWORK, {"net": True, "eth": True, "wifi": True}),
    "neither": (HEAD, {"net": False, "eth": False, "wifi": False}),
    "wifi-off": (HEAD + "  wifi: false\n", {"net": False, "eth": False, "wifi": False}),
    "empty-network": (HEAD + "  network: []\n", {"net": False, "eth": False, "wifi": False}),
}


def _load(tmp_path: Path, name: str) -> dict:
    root = tmp_path / name
    (root / "boards" / name).mkdir(parents=True)
    (root / "boards" / name / "board.yaml").write_text(BOARDS[name][0], encoding="utf-8")
    return capabilities.load_board_yaml(root, name)


def test_net_and_eth_are_marker_capabilities():
    assert capabilities.CAPABILITY_MAP["net"]["sources"] == []
    assert capabilities.CAPABILITY_MAP["eth"]["sources"] == []
    assert capabilities.CAPABILITY_MAP["eth"]["board_key"] == ["network"]
    assert capabilities.CAPABILITY_MAP["wifi"]["board_key"] == ["wifi"]


@pytest.mark.parametrize("name", sorted(BOARDS))
@pytest.mark.parametrize("cap", ["net", "eth", "wifi"])
def test_each_board_shape_has_the_expected_markers(tmp_path, name, cap):
    cfg = _load(tmp_path, name)
    want = BOARDS[name][1][cap]
    assert (capabilities.unavailable([cap], cfg) is None) is want
    if want:
        assert capabilities.resolve([cap], cfg, SDK) == []
    else:
        with pytest.raises(capabilities.CapabilityMissing, match=cap):
            capabilities.resolve([cap], cfg, SDK)


def test_the_fixtures_cover_the_four_shapes_of_the_spec():
    assert {"wifi-only", "network-only", "both", "neither"} <= set(BOARDS)
    assert len({tuple(sorted(v[1].items())) for v in BOARDS.values()}) == 4


def test_an_app_declaring_net_is_skipped_on_a_board_with_no_link(tmp_path):
    cfg = _load(tmp_path, "neither")
    assert "net" in capabilities.unavailable(["net"], cfg)
    assert capabilities.unavailable(["net"], _load(tmp_path, "both")) is None


def test_validate_requires_knows_eth(capsys):
    requires.validate_requires({"eth": True})
    err = capsys.readouterr().err
    assert "unknown key" not in err
    assert "not checked" not in err
