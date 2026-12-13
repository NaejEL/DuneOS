"""SPEC-release-01 criterion 8 — the ESP Web Tools manifest. Pure values: the
IDF target is passed in, never read from a generated file."""

import pytest

from dbt import release


def pair():
    return (release.web_tools_manifest("m5stack-cardputer", "9.8.7", "esp32s3"),
            release.web_tools_manifest("m5stack-cardputer", "9.8.7", "esp32s3",
                                       update=True))


def test_the_manifest_names_the_board_the_version_and_the_erase_prompt():
    m = pair()[0]
    assert "DuneOS" in m["name"] and "m5stack-cardputer" in m["name"]
    assert m["version"] == "9.8.7"


def test_a_full_install_does_not_prompt_and_an_update_does():
    full, update = pair()
    assert full["new_install_prompt_erase"] is False
    assert update["new_install_prompt_erase"] is True


def test_the_two_manifests_differ_only_in_the_erase_prompt():
    full, update = pair()
    assert {**full, "new_install_prompt_erase": None} == \
        {**update, "new_install_prompt_erase": None}
    assert full["new_install_improv_wait_time"] == 0


def test_one_build_with_the_chip_family_and_a_relative_part_at_offset_zero():
    m = pair()[1]
    assert m["builds"] == [{
        "chipFamily": "ESP32-S3",
        "parts": [{"path": "duneos-m5stack-cardputer-v9.8.7.bin", "offset": 0}],
    }]


def test_an_unsupported_target_is_refused_by_name():
    with pytest.raises(release.ReleaseError, match="esp8266"):
        release.web_tools_manifest("some-board", "9.8.7", "esp8266")
