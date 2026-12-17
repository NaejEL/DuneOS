"""SHOTS-01 — Target.get_file: read one file back from the SD target."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.sdtarget import DeployError, DirTarget  # noqa: E402
from dbt.tests.test_sd_target import FakeMtp, mtp  # noqa: E402


def test_dir_target_returns_the_bytes(tmp_path):
    (tmp_path / "shots").mkdir()
    (tmp_path / "shots" / "a-1.shot").write_bytes(b"abc")
    assert DirTarget(tmp_path).get_file("shots/a-1.shot") == b"abc"


def test_dir_target_missing_file_is_explicit(tmp_path):
    with pytest.raises(DeployError, match="shots/none.shot"):
        DirTarget(tmp_path).get_file("shots/none.shot")


def test_mtp_target_returns_the_bytes():
    fake = FakeMtp()
    fake.preload("shots/a-1.shot", b"xyz")
    _, target = mtp(fake)
    assert target.get_file("shots/a-1.shot") == b"xyz"


def test_mtp_target_sees_a_file_created_after_it_listed_the_folder():
    fake = FakeMtp()
    fake.preload("shots/a-1.shot", b"one")
    _, target = mtp(fake)
    target.get_file("shots/a-1.shot")
    fake.preload("shots/a-2.shot", b"two")
    assert target.get_file("shots/a-2.shot") == b"two"


def test_mtp_target_missing_file_is_explicit():
    fake = FakeMtp()
    fake.preload("shots/a-1.shot", b"one")
    _, target = mtp(fake)
    with pytest.raises(DeployError, match="not found"):
        target.get_file("shots/b-1.shot")
    with pytest.raises(DeployError, match="not found"):
        target.get_file("nodir/b-1.shot")
