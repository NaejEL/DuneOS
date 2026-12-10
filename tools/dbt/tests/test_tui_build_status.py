"""TUI-01 — the TUI's Build App reports a capability skip as skipped.

`dbt build` exits EXIT_SKIPPED when the app does not apply to the active board.
The worker is a Textual `@work` thread and cannot be driven from pytest, so the
decision lives in `build_status` and `DbtApp._report_build_single`, driven here
with a FakeApp the way test_tui_sdkconfig_guard.py does.
"""

import inspect
import re

import pytest

from dbt import cli, constants, tui

GREEN, AMBER, RED = "#3fb950", "#d29922", "#f85149"


def _source(name: str) -> str:
    return inspect.getsource(getattr(tui.DbtApp, name))


class FakeApp:
    def __init__(self):
        self.logged: list = []
        self.errors: list = []

    def call_from_thread(self, fn, *args):
        return fn(*args)

    def _log(self, msg):
        self.logged.append(msg)

    def _err(self, title, body):
        self.errors.append((title, body))


def _report(rc: int, name: str = "i2cscope") -> FakeApp:
    app = FakeApp()
    tui.DbtApp._report_build_single(app, name, rc)
    return app


# --- AC1 -------------------------------------------------------------------

def test_success_is_built_in_green():
    label, colour = tui.build_status(0)
    assert "built" in label.lower()
    assert colour == GREEN


def test_skip_is_skipped_in_amber_and_never_failed():
    label, colour = tui.build_status(cli.EXIT_SKIPPED)
    assert "skipped" in label.lower()
    assert "fail" not in label.lower()
    assert colour == AMBER


def test_failure_is_failed_in_red():
    label, colour = tui.build_status(1)
    assert "fail" in label.lower()
    assert colour == RED


# --- AC2 -------------------------------------------------------------------

def test_cli_reexports_the_constant_the_tui_maps():
    assert cli.EXIT_SKIPPED is constants.EXIT_SKIPPED
    assert tui.EXIT_SKIPPED is constants.EXIT_SKIPPED


def test_mapping_names_exit_skipped_not_a_bare_two():
    src = inspect.getsource(tui.build_status)
    assert "EXIT_SKIPPED" in src
    assert not re.search(r"rc\s*[=!]=\s*2\b", src)


# --- AC3 -------------------------------------------------------------------

def test_worker_delegates_to_the_mapping():
    worker = _source("_worker_build_single")
    assert "self._report_build_single(" in worker
    assert '"Build failed"' not in worker
    assert "build_status(rc)" in _source("_report_build_single")


def test_error_modal_is_guarded_by_the_failure_outcome():
    src = _source("_report_build_single")
    guard = src.index("if colour == BUILD_FAILED_COLOUR:")
    assert guard < src.index("self._err") < src.index("return")


# --- AC4 -------------------------------------------------------------------

def test_skip_logs_amber_with_the_app_name_and_no_modal():
    app = _report(cli.EXIT_SKIPPED)
    assert app.errors == []
    assert len(app.logged) == 1
    assert AMBER in app.logged[0]
    assert "i2cscope" in app.logged[0]


@pytest.mark.parametrize("rc", [1, -15])
def test_failure_raises_one_error_modal(rc):
    app = _report(rc)
    assert len(app.errors) == 1
    assert app.errors[0][0] == "Build failed"
    assert app.logged == []


def test_success_logs_green():
    app = _report(0)
    assert app.errors == []
    assert len(app.logged) == 1
    assert GREEN in app.logged[0]
    assert "i2cscope" in app.logged[0]


# --- AC5 -------------------------------------------------------------------

@pytest.mark.parametrize("worker", ["_worker_build_all", "_worker_flash_sd"])
def test_build_all_and_deploy_sd_still_branch_on_nonzero(worker):
    src = _source(worker)
    assert "if rc != 0:" in src
    branch = src[src.index("if rc != 0:"):]
    assert branch.index("self._err") < branch.index("else:")
    assert "#3fb950" in branch[branch.index("else:"):]
    assert "build_status" not in src
