"""tests/board/shell-run-01.yaml runs only bins that the boards' profiles carry in flash (AC14).

A bin that is only on the SD card, or on no card at all (the M5Stack Core has none), either fails
the step or lets a stale copy answer instead of the image's. The script and the profiles are read
from the git index (LEG-38).
"""

import re
import shlex
import subprocess
from pathlib import Path

import pytest
import yaml

from dbt import shell
from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
SCRIPT = "tests/board/shell-run-01.yaml"
PROFILES = ["cardputer-full", "t-embed-full", "m5stack-core-netram"]
BUILTINS = {"echo", "jobs", "wait", "cd", "test", "["}
NO_SUCH_COMMAND = "run"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _steps(tmp_path):
    copy = tmp_path / "shell-run-01.yaml"
    copy.write_text(_git("show", f":{SCRIPT}"), encoding="utf-8")
    return shell.parse_script(copy)


def _commands(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step["command"]
        elif step["kind"] == "repeat":
            yield from _commands(step["steps"])


def bins_of(command: str) -> set[str]:
    command = re.sub(r"\s*\d*>&\d+", "", command)
    command = re.sub(r"\s*\d*>>?\s*\S+", "", command)
    found = set()
    for segment in re.split(r"&&|\|\||;|\||&", command):
        try:
            words = shlex.split(segment)
        except ValueError:
            words = segment.split()
        if words and words[0] not in BUILTINS:
            found.add(words[0])
    return found


def test_the_script_names_run_only_to_prove_it_is_gone(tmp_path):
    steps = [s for s in _steps(tmp_path) if s["kind"] == "run"]
    gone = [s for s in steps if s["command"].split()[0] == NO_SUCH_COMMAND]
    assert [s["command"] for s in gone] == ["run ls"]
    assert gone[0]["status"] == 127


def test_the_script_covers_the_jobs_the_spec_names(tmp_path):
    commands = list(_commands(_steps(tmp_path)))
    for needed in ("sleep 30 &", "kill $!; sleep 1; jobs", "ls / &; sleep 1", "ls / > /tmp/o 2>&1 &", "wait",
                   "start-stop-daemon -S -b -x /bin/sleep -- 60", "killall sleep"):
        assert needed in commands, needed
    assert commands.count("sleep 2 &") == 2
    assert commands.count("sleep 20 &") == 4


@pytest.mark.parametrize("profile", PROFILES)
def test_every_bin_of_the_script_is_in_flash_on_each_board(tmp_path, profile):
    needed = set()
    for command in _commands(_steps(tmp_path)):
        needed |= bins_of(command)
    needed.discard(NO_SUCH_COMMAND)
    doc = expand_doc(yaml.safe_load(_git("show", f":profiles/{profile}/profile.yaml")))
    flash = set(doc["apps_flash"])
    assert needed <= flash, f"{profile}: not in flash: {sorted(needed - flash)}"


def test_the_bins_of_a_command_leave_out_redirections_and_job_marks():
    assert bins_of("ls / > /tmp/o 2>&1 &") == {"ls"}
    assert bins_of("ls / &; sleep 1") == {"ls", "sleep"}
    assert bins_of("wait") == set()
    assert bins_of("kill $!") == {"kill"}
