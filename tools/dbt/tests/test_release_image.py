"""SPEC-release-01 criterion 7 — the merged flash image, on fake parts."""

import pytest

from dbt import release

FLASH_ARGS = """\
--flash-mode dio --flash-freq 80m --flash-size 8MB
0x0 bootloader/bootloader.bin
0x8000 partition_table/partition-table.bin
0x10000 duneos.bin
"""

BLOBS = {
    "bootloader/bootloader.bin": b"\x01" * 0x200,
    "partition_table/partition-table.bin": b"\x02" * 0x100,
    "duneos.bin": b"\x03" * 0x3000,
}
SYSBIN_OFFSET = 0x200000
SYSBIN = b"\x04" * 0x1800


def merge(sysbin_offset=SYSBIN_OFFSET, sysbin=SYSBIN, flash_args=FLASH_ARGS):
    return release.merged_image(flash_args, BLOBS.__getitem__, sysbin_offset, sysbin)


def test_the_image_ends_at_the_end_of_sysbin():
    assert len(merge()) == SYSBIN_OFFSET + len(SYSBIN)


def test_every_part_is_in_the_image_unchanged():
    image = merge()
    assert image[0:0x200] == BLOBS["bootloader/bootloader.bin"]
    assert image[0x8000:0x8100] == BLOBS["partition_table/partition-table.bin"]
    assert image[0x10000:0x13000] == BLOBS["duneos.bin"]
    assert image[SYSBIN_OFFSET:] == SYSBIN


def test_gaps_between_parts_are_erased_flash():
    image = merge()
    for lo, hi in ((0x200, 0x8000), (0x8100, 0x10000), (0x13000, SYSBIN_OFFSET)):
        assert set(image[lo:hi]) == {0xFF}, hex(lo)


def test_overlapping_parts_are_refused():
    with pytest.raises(release.ReleaseError, match="overlaps"):
        merge(sysbin_offset=0x12000)


def test_a_part_past_the_declared_flash_size_is_refused():
    with pytest.raises(release.ReleaseError, match="overflows"):
        merge(sysbin_offset=0x7FFF00)


def test_flash_args_without_a_flash_size_is_refused():
    with pytest.raises(release.ReleaseError, match="flash-size"):
        merge(flash_args="0x0 bootloader/bootloader.bin\n")
