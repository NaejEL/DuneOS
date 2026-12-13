"""SPEC-release-01 criterion 8 — the ESP Web Tools manifest. Pure values: the
IDF target is passed in, never read from a generated file."""

import pytest

from dbt import release


def test_the_manifest_names_the_board_the_version_and_the_erase_prompt():
    m = release.web_tools_manifest("m5stack-cardputer", "9.8.7", "esp32s3")
    assert "DuneOS" in m["name"] and "m5stack-cardputer" in m["name"]
    assert m["version"] == "9.8.7"
    assert m["new_install_prompt_erase"] is True


def test_one_build_with_the_chip_family_and_a_relative_part_at_offset_zero():
    m = release.web_tools_manifest("m5stack-cardputer", "9.8.7", "esp32s3")
    assert m["builds"] == [{
        "chipFamily": "ESP32-S3",
        "parts": [{"path": "duneos-m5stack-cardputer-v9.8.7.bin", "offset": 0}],
    }]


def test_an_unsupported_target_is_refused_by_name():
    with pytest.raises(release.ReleaseError, match="esp8266"):
        release.web_tools_manifest("some-board", "9.8.7", "esp8266")
