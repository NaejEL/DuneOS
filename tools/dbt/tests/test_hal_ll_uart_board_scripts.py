"""The UART board scripts only use `stty` words the shipped stty accepts, and its own output
satisfies every `expect` of the script (the parser, applier and formatter of
apps/system/bin/stty/stty_cli.c, run on the console's 115200 8N1), so a script that no board
could pass fails here. Compiled with the host compiler into tmp_path."""

import re
import shutil
import subprocess
from pathlib import Path

import pytest

from dbt import shell

REPO_ROOT = Path(__file__).resolve().parents[3]
SCRIPTS = sorted(
    REPO_ROOT / name for name in subprocess.run(
        ["git", "ls-files", "tests/board/hal-ll-uart*.yaml"], cwd=REPO_ROOT, text=True,
        capture_output=True, check=True).stdout.split())


@pytest.fixture(scope="module")
def stty_check(tmp_path_factory):
    cc = shutil.which("gcc") or shutil.which("cc")
    if cc is None:
        pytest.skip("no host C compiler")
    out = tmp_path_factory.mktemp("sttycheck") / "stty_script_check"
    stty = REPO_ROOT / "apps" / "system" / "bin" / "stty"
    subprocess.run([cc, "-std=c17", "-D_DEFAULT_SOURCE", f"-I{stty}",
                    str(REPO_ROOT / "tests" / "host" / "stty_script_check.c"),
                    str(stty / "stty_cli.c"), "-o", str(out)], check=True)
    return out


def _runs(steps):
    for step in steps:
        if step["kind"] == "run":
            yield step
        elif step["kind"] == "repeat":
            yield from _runs(step["steps"])


def test_the_scripts_are_there():
    assert [p.name for p in SCRIPTS] == ["hal-ll-uart-cardputer.yaml", "hal-ll-uart-console.yaml",
                                         "hal-ll-uart-probe-cardputer.yaml", "hal-ll-uart-probe.yaml",
                                         "hal-ll-uart-termios.yaml", "hal-ll-uart.yaml"]
    assert not (REPO_ROOT / "tests/board/hal-ll-uart-transfer.yaml").exists() or \
        "tests/board/hal-ll-uart-transfer.yaml" not in subprocess.run(
            ["git", "ls-files"], cwd=REPO_ROOT, text=True, capture_output=True).stdout


STTY_SCRIPTS = [p for p in SCRIPTS if "command: stty" in p.read_text(encoding="utf-8")]


def test_a_script_with_stty_steps_is_checked():
    assert [p.name for p in STTY_SCRIPTS] == ["hal-ll-uart-console.yaml", "hal-ll-uart-termios.yaml"]


@pytest.mark.parametrize("script", STTY_SCRIPTS, ids=lambda p: p.name)
def test_every_stty_step_passes_the_shipped_stty(script, stty_check):
    steps = [s for s in _runs(shell.parse_script(script)) if s["command"].split()[:1] == ["stty"]]
    assert steps
    commands = [s["command"] for s in steps]
    answer = subprocess.run([str(stty_check)], input="\n".join(commands) + "\n", text=True,
                            capture_output=True, check=True).stdout
    blocks = answer.split("--\n")[:-1]
    assert len(blocks) == len(steps)
    for step, block in zip(steps, blocks):
        refused = block.startswith("REFUSED")
        assert refused == (step["status"] not in (0,)), (step["command"], block)
        for rx in step["expect"]:
            assert any(rx.search(line) for line in block.splitlines()), (step["command"], rx.pattern, block)
        for rx in step["expect_not"]:
            assert not any(rx.search(line) for line in block.splitlines()), (step["command"], rx.pattern)


def test_the_termios_script_does_not_change_the_rate_the_pc_follows():
    steps = shell.parse_script(REPO_ROOT / "tests" / "board" / "hal-ll-uart-termios.yaml")
    for step in _runs(steps):
        words = step["command"].split()
        if words[:1] == ["stty"]:
            assert not any(re.fullmatch(r"\d+", w) and w != "115200" for w in words[1:]), step["command"]
