"""25.7 — `dbt shell` is wired into the CLI and documents what it takes."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli  # noqa: E402


def _help(capsys, *argv):
    with pytest.raises(SystemExit) as exc:
        cli.main([*argv, "--help"])
    assert exc.value.code == 0
    return capsys.readouterr().out


def test_shell_run_help_names_the_options(capsys):
    out = _help(capsys, "shell", "run")
    for option in ("--port", "--usb", "--timeout", "--interrupt-after"):
        assert option in out


def test_shell_help_lists_the_subcommands(capsys):
    out = _help(capsys, "shell")
    for name in ("run", "wait", "klog", "script"):
        assert name in out


def test_reboot_help_names_usb_and_wait_prompt(capsys):
    out = _help(capsys, "reboot")
    assert "--usb" in out and "--wait-prompt" in out


def test_shell_without_a_subcommand_is_a_usage_error():
    with pytest.raises(SystemExit) as exc:
        cli.main(["shell"])
    assert exc.value.code == 2
