"""AUDIO-01 — the AUDIO permission bit, the `audio` capability and the tone
app's manifest (AC6, AC11, AC14).

Tracked files (board.yaml, abi.h, the tone manifest, the profiles) are read
from the git index (LEG-38); every other board is a dict built here.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities, capability_map, requires  # noqa: E402
from dbt.tests.profile_index import expand_doc  # noqa: E402

AUDIO = 1 << 11
SPEAKER_BOARDS = ("m5stack-cardputer", "lilygo-t-embed-cc1101")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def _indexed(path):
    return _git("show", f":{path}")


def _indexed_board(name):
    return yaml.safe_load(_indexed(f"boards/{name}/board.yaml"))


def _speaker_board():
    return {"board": {"name": "testboard", "cpu": "esp32s3",
                      "audio": {"speaker": {"type": "i2s", "bclk_pin": 41,
                                            "ws_pin": 43, "dout_pin": 42}}}}


def _bare_board():
    return {"board": {"name": "testboard", "cpu": "esp32s3"}}


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _tone_manifest():
    return yaml.safe_load(_indexed("apps/user/tone/duneos.yaml"))


# --- AC6: the permission bit ---------------------------------------------------

def test_abi_defines_perm_audio_without_an_abi_bump():
    abi = _indexed("kernel/duneos_kernel/include/duneos/abi.h")
    assert re.search(r"#define\s+DUNEOS_PERM_AUDIO\s+\(1u << 11\)", abi)
    # DUNEOS_PERM_AUDIO was added at (1u << 11) without needing its own bump;
    # the ABI version is pinned from below (6 since SETTINGS-06 added settimeofday
    # and DUNEOS_PERM_TIME) so a later bump keeps this guard green but an
    # accidental drop does not.
    assert int(re.search(r"#define\s+DUNEOS_ABI_VERSION\s+(\d+)\b", abi).group(1)) >= 6


def test_capability_map_names_the_bit_and_its_driver():
    assert capability_map.PERM_NAMES[AUDIO] == "DUNEOS_PERM_AUDIO"
    assert capability_map.PERM_TO_CONFIG[AUDIO] == ["CONFIG_DUNEOS_DRV_I2S"]


def test_check_app_wants_the_i2s_driver():
    missing = capability_map.check_app("tone", AUDIO, ["CONFIG_DUNEOS_DRV_GPIO=y"])
    assert any("DUNEOS_PERM_AUDIO" in m and "CONFIG_DUNEOS_DRV_I2S" in m
               for m in missing), missing
    assert capability_map.check_app("tone", AUDIO, ["CONFIG_DUNEOS_DRV_I2S=y"]) == []


# --- AC11: the capability ------------------------------------------------------

def test_audio_is_a_marker_capability_keyed_on_the_speaker():
    spec = capabilities.CAPABILITY_MAP["audio"]
    assert spec["board_key"] == ["audio", "speaker", "type"]
    assert spec["sources"] == []


def test_boardgen_emits_the_dsp_node_for_a_speaker_board():
    hdr = _defines(boardgen.generate(_speaker_board(), "testboard", ["audio"]))
    assert hdr["DUNEOS_AUDIO_DEV"] == '"/dev/dsp"'


def test_boardgen_emits_no_audio_block_without_a_speaker():
    text = boardgen.generate(_bare_board(), "testboard", ["audio"])
    assert "DUNEOS_AUDIO_" not in text


def test_boardgen_keeps_the_block_away_from_apps_that_do_not_ask():
    text = boardgen.generate(_speaker_board(), "testboard", ["display"])
    assert "DUNEOS_AUDIO_" not in text


def test_an_audio_app_is_buildable_on_a_speaker_board():
    caps = ["audio"]
    assert capabilities.unavailable(caps, _speaker_board()) is None
    assert capabilities.resolve(caps, _speaker_board(), REPO_ROOT / "sdk") == []
    assert requires.unmet({"requires": {"audio": "i2s"}}, _speaker_board()) == []


def test_an_audio_app_is_skipped_on_a_board_without_a_speaker():
    caps = ["audio"]
    assert "audio" in capabilities.unavailable(caps, _bare_board())
    with pytest.raises(capabilities.CapabilityMissing, match="audio"):
        capabilities.resolve(caps, _bare_board(), REPO_ROOT / "sdk")
    assert requires.unmet({"requires": {"audio": "i2s"}}, _bare_board()) == \
        ["audio (board has none)"]


def test_a_mic_alone_is_not_a_speaker():
    board = {"board": {"name": "t", "cpu": "esp32s3",
                       "audio": {"mic": {"type": "pdm", "clk_pin": 1, "data_pin": 2}}}}
    assert capabilities.unavailable(["audio"], board) is not None


def test_requires_names_a_wrong_bus():
    unmet = requires.unmet({"requires": {"audio": "pdm"}}, _speaker_board())
    assert unmet == ["audio: pdm (board has i2s)"]


@pytest.mark.parametrize("name", SPEAKER_BOARDS)
def test_both_speaker_boards_serve_the_tone_app(name):
    board = _indexed_board(name)
    manifest = _tone_manifest()
    assert capabilities.unavailable(manifest["capabilities"], board) is None
    assert requires.unmet(manifest, board) == []


# --- AC14: the tone app --------------------------------------------------------

def test_tone_manifest_carries_audio_and_a_heap():
    m = _tone_manifest()
    assert m["permissions"] & AUDIO
    assert m["heap_size"] > 0
    assert m["requires"] == {"audio": "i2s"}
    assert "audio" in m["capabilities"]


@pytest.mark.parametrize("path", ["profiles/cardputer-full/profile.yaml",
                                  "profiles/t-embed-full/profile.yaml"])
def test_tone_ships_in_every_full_profile(path):
    """FULL-01: a full profile ships every app its board runs, tone included."""
    prof = expand_doc(yaml.safe_load(_indexed(path)))
    assert "tone" in prof["apps_sd"] + prof["apps_flash"], path


# --- PORT-P4-09: the Guition ----------------------------------------------------

def test_the_guition_serves_the_audio_capability():
    board = _indexed_board("guition-jc4880p443c")
    assert capabilities.unavailable(["audio"], board) is None
    assert requires.unmet({"requires": {"audio": "i2s"}}, board) == []
    lines = []
    boardgen._audio_block(board["board"], lines)
    assert any("DUNEOS_AUDIO_DEV" in line for line in lines)


def test_test_audio_manifest_and_profile():
    m = yaml.safe_load(_indexed("apps/user/test_audio/duneos.yaml"))
    assert m["requires"] == {"audio": "i2s"}
    assert m["permissions"] & AUDIO
    assert m["permissions"] & (1 << 5)          # FS_READ
    assert m["heap_size"] > 0
    prof = expand_doc(yaml.safe_load(_indexed("profiles/guition-jc4880p443c-default/profile.yaml")))
    assert "test_audio" in prof["apps_flash"]
    for path in ("profiles/cardputer-full/profile.yaml", "profiles/t-embed-full/profile.yaml"):
        other = expand_doc(yaml.safe_load(_indexed(path)))
        assert "test_audio" not in other["apps_flash"] + other["apps_sd"], path
