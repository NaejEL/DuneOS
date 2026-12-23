"""PORT-P4-10: the PC half of `dbt companion` against a fake board shell.

No serial port, no `tools/dbt.py`: `update` and `list_companions` take the session as a
parameter. The fake answers the commands the real `fwupdmgr` would.
"""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
try:
    from dbt import companion, shell
finally:
    sys.path.remove(str(REPO_ROOT / "tools"))

LINE = ("c6 chip=esp32c6 running={running} pinned=2.11.7 image=present recovery=physical "
        "verdict={verdict}\n")


class FakeBoard:
    def __init__(self, running="2.3.2", after="2.11.7", dry=0, apply=0, apply_outcome="ok"):
        self.running, self.after = running, after
        self.dry, self.apply, self.apply_outcome = dry, apply, apply_outcome
        self.commands, self.rebooted = [], False

    def run(self, command, timeout):
        self.commands.append(command)
        if command == "fwupdmgr get-devices":
            running = self.after if self.rebooted else self.running
            verdict = "match" if running == "2.11.7" else "update-available"
            return shell.RunResult(LINE.format(running=running, verdict=verdict), 0, "ok")
        if "--dry-run" in command:
            return shell.RunResult("update c6: plan\n" if self.dry == 0 else "refused: why\n",
                                   self.dry, "ok")
        if "--yes" in command:
            return shell.RunResult("updating\n", self.apply if self.apply else None,
                                   self.apply_outcome)
        raise AssertionError(command)

    def wait_reboot(self, budget):
        self.rebooted = True


def run(board, **kw):
    out = []
    answers = kw.pop("answers", ["c6"])
    code = companion.update(board, "c6", out=out.append, confirm=lambda _p: answers.pop(0), **kw)
    return code, "\n".join(out)


def test_list_parses_what_fwupd_prints():
    out = []
    code = companion.list_companions(FakeBoard(), out=out.append)
    assert code == 0
    assert "c6: esp32c6 running 2.3.2, pinned 2.11.7" in out[0]


def test_a_successful_update_is_dry_run_then_confirmed_then_applied_then_verified():
    board = FakeBoard()
    code, text = run(board)
    assert code == 0
    assert "now runs 2.11.7" in text
    assert board.commands == ["fwupdmgr get-devices", "fwupdmgr update c6 --dry-run",
                              "fwupdmgr update c6 --yes", "fwupdmgr get-devices"]
    assert board.rebooted


def test_dry_run_sends_no_apply_and_asks_nothing():
    board = FakeBoard()
    code, _ = run(board, dry_run=True, answers=[])
    assert code == 0
    assert all("--yes" not in c for c in board.commands)


def test_a_wrong_typed_id_sends_nothing():
    board = FakeBoard()
    code, text = run(board, answers=["yes"])
    assert code != 0 and "not confirmed" in text
    assert all("--yes" not in c for c in board.commands)


def test_a_board_refusal_status_is_passed_through_and_nothing_is_applied():
    board = FakeBoard(dry=14)
    code, text = run(board)
    assert code == 14 and "refused: why" in text
    assert all("--yes" not in c for c in board.commands)


def test_an_apply_refusal_is_passed_through():
    board = FakeBoard(apply=18)
    code, _ = run(board)
    assert code == 18 and not board.rebooted


def test_an_update_that_did_not_take_is_a_failure():
    board = FakeBoard(after="2.3.2")
    code, text = run(board)
    assert code != 0 and "did not take" in text


def test_force_needs_a_reason_and_carries_it_to_both_commands():
    board = FakeBoard()
    code, text = run(board, force=True)
    assert code == companion.EXIT_USAGE and "--reason" in text
    assert board.commands == []

    board = FakeBoard()
    code, _ = run(board, force=True, reason="bisecting")
    assert code == 0
    assert board.commands[1] == 'fwupdmgr update c6 --dry-run --force --reason "bisecting"'
    assert board.commands[2] == 'fwupdmgr update c6 --yes --force --reason "bisecting"'


def test_a_reason_with_a_quote_is_refused():
    board = FakeBoard()
    try:
        run(board, force=True, reason='say "hi"')
    except companion.CompanionError:
        return
    raise AssertionError("a quote in the reason must be refused")


def test_an_unknown_companion_is_a_failure():
    out = []
    code = companion.update(FakeBoard(), "nope", out=out.append, confirm=lambda _p: "nope")
    assert code != 0


def test_the_image_check_catches_a_wrong_chip_version_or_size():
    good = bytearray(200)
    good[0] = 0xE9
    good[12] = 0x0D
    good[32:36] = companion.APP_DESC_MAGIC
    good[48:54] = b"2.11.7"
    assert companion.inspect_image(bytes(good), "esp32c6", "2.11.7", 1000) == []
    assert companion.inspect_image(bytes(good), "esp32s3", "2.11.7", 1000)
    assert companion.inspect_image(bytes(good), "esp32c6", "2.11.8", 1000)
    assert companion.inspect_image(bytes(good), "esp32c6", "2.11.7", 100)
    assert companion.inspect_image(b"\x00" * 200, "esp32c6", "2.11.7", 1000)
