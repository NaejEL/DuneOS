"""SPEC-release-01 criteria 4-6 — the verb, the tag check and the board guard.

Entered through dbt.cli.main() (never tools/dbt.py: it bootstraps a venv). The
build steps are fakes that fail the test when called: both refusals must happen
before anything is built."""

import pytest

from dbt import cli, release

ABI = '#define DUNEOS_ABI_VERSION 7\n#define DUNEOS_VERSION_STRING "1.7.3"\n'
CHANGELOG = "## [Unreleased]\n\n## [1.7.3]\n"
PROFILE = {"name": "p", "board": "board-a", "apps_flash": []}


def forbidden(name):
    def call(*_a):
        pytest.fail(f"{name} ran before the refusal")
    return call


def steps(active="board-a"):
    return release.Steps(
        check_profile=forbidden("check_profile"),
        build_firmware=forbidden("build_firmware"), build_apps=forbidden("build_apps"),
        build_sysbin=forbidden("build_sysbin"),
        sysbin_offset=forbidden("sysbin_offset"), idf_target=forbidden("idf_target"),
        active_board=lambda: active, candidates=forbidden("candidates"),
        partitions_csv=forbidden("partitions_csv"))


def test_release_help_names_its_flags(capsys):
    with pytest.raises(SystemExit) as exc:
        cli.main(["release", "--help"])
    assert exc.value.code == 0
    out = capsys.readouterr().out
    for flag in ("--profile", "--out", "--tag", "--check-only"):
        assert flag in out


def test_a_tag_that_is_not_v_plus_the_version_is_refused_naming_both():
    with pytest.raises(release.ReleaseError, match=r"v1\.7\.9.*v1\.7\.3"):
        release.run_release(PROFILE, "v1.7.9", None, steps(), ABI, CHANGELOG)


def test_a_missing_changelog_heading_is_refused_naming_the_version():
    with pytest.raises(release.ReleaseError, match=r"CHANGELOG.*1\.7\.3"):
        release.run_release(PROFILE, None, None, steps(), ABI, "## [Unreleased]\n")


def test_the_decision_function_accepts_the_matching_tag():
    assert release.decide_tag("v1.7.3", "1.7.3", CHANGELOG) == "v1.7.3"
    assert release.decide_tag(None, "1.7.3", CHANGELOG) == "v1.7.3"


def test_the_cli_refuses_a_wrong_tag_before_any_build(monkeypatch):
    monkeypatch.setattr(release, "make_steps", steps)
    with pytest.raises(SystemExit) as exc:
        cli.main(["release", "--profile", "cardputer-release", "--tag", "v0.0.1"])
    message = str(exc.value.code)
    assert "v0.0.1" in message and message.startswith("ERROR")
    assert "DUNEOS_VERSION_STRING" in message


def test_a_profile_for_another_board_is_refused_before_any_build():
    with pytest.raises(release.ReleaseError, match=r"board-a.*board-b"):
        release.run_release(PROFILE, None, None, steps(active="board-b"), ABI, CHANGELOG)


def test_the_board_guard_decision_function():
    release.decide_board("board-a", "board-a")
    with pytest.raises(release.ReleaseError, match="not set"):
        release.decide_board("board-a", None)
    with pytest.raises(release.ReleaseError, match="board-a.*board-b"):
        release.decide_board("board-a", "board-b")


def test_a_version_that_breaks_the_abi_rule_is_refused_before_any_build():
    abi = '#define DUNEOS_ABI_VERSION 8\n#define DUNEOS_VERSION_STRING "1.7.3"\n'
    with pytest.raises(release.ReleaseError, match="minor 7"):
        release.run_release(PROFILE, None, None, steps(), abi, CHANGELOG)
