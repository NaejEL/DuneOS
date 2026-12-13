"""SPEC-release-01 criteria 1-2 — one version source, and a changelog that names it.

Tracked content is read from the git index (LEG-38): `git add` before running.
"""

import re
import subprocess
from pathlib import Path

import pytest

from dbt import release

REPO_ROOT = Path(__file__).resolve().parents[3]
ABI_PATH = "kernel/duneos_kernel/include/duneos/abi.h"


def git(*args, check=True):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True)
    if check and proc.returncode != 0:
        raise AssertionError(proc.stderr.decode(errors="replace"))
    return proc


def blob(path):
    sha = git("ls-files", "-s", "--", path).stdout.decode().split()[1]
    return git("cat-file", "blob", sha).stdout.decode()


@pytest.fixture(scope="module")
def abi_text():
    return blob(ABI_PATH)


def test_the_reader_returns_the_version_written_in_abi_h(abi_text):
    independent = re.search(r'DUNEOS_VERSION_STRING\s+"([^"]+)"', abi_text).group(1)
    assert release.read_version(abi_text) == independent
    assert re.fullmatch(r"\d+\.\d+\.\d+", independent)


@pytest.mark.parametrize("text", [
    "",
    "#define DUNEOS_ABI_VERSION 5\n",
    '#define DUNEOS_VERSION_STRING "1.2"\n',
    '#define DUNEOS_VERSION_STRING "v1.2.3"\n',
    "#define DUNEOS_VERSION_STRING 1.2.3\n",
])
def test_a_missing_or_malformed_version_raises_a_named_error(text):
    with pytest.raises(release.ReleaseError, match="DUNEOS_VERSION_STRING"):
        release.read_version(text)


def test_a_missing_abi_version_raises_a_named_error():
    with pytest.raises(release.ReleaseError, match="DUNEOS_ABI_VERSION"):
        release.read_abi_version('#define DUNEOS_VERSION_STRING "1.2.3"\n')


def test_no_other_tracked_file_carries_the_version_literal(abi_text):
    version = release.read_version(abi_text)
    hits = git("grep", "--cached", "-l", "-F", version, "--", "tools", ".github",
               "profiles", "CMakeLists.txt", "mkdocs.yml", check=False)
    assert hits.returncode == 1, (
        "the version is written once, in abi.h; found in: "
        + hits.stdout.decode(errors="replace"))


def test_the_minor_number_equals_the_abi_version(abi_text):
    version = release.read_version(abi_text)
    release.check_version_rule(version, release.read_abi_version(abi_text))


def test_an_abi_bump_without_a_version_bump_is_refused():
    with pytest.raises(release.ReleaseError, match="minor 5.*DUNEOS_ABI_VERSION is 6"):
        release.check_version_rule("1.5.2", 6)


def test_the_changelog_names_unreleased_and_the_current_version(abi_text):
    changelog = blob("CHANGELOG.md")
    version = release.read_version(abi_text)
    assert re.search(r"^## \[Unreleased\]", changelog, re.MULTILINE)
    assert release.changelog_has_version(changelog, version)


def test_a_changelog_without_the_version_heading_is_refused():
    assert not release.changelog_has_version("## [Unreleased]\n## [9.9.9]\n", "1.2.3")
