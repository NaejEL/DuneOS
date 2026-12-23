"""tests/board/cdc-burst.yaml runs through the real `dbt shell script` against a fake console.

The fake board interprets only what the script types: the `P=` assignment, the two `for` loops and
`run /sd/apps/test_netmem.dap logs <n> <ms>` of each burst. It proves the script parses, every
burst line fits the shell's 255 B line limit with dbt's sentinel, every burst passes its `expect`
lines, and the command's structure holds (the fake console reads the line in order, so a burstlog
line sits between L01 and L30). The board's console order is guaranteed by construction (one
command line, the logger in the foreground), not asserted here. It does not time the board: the
board run reads the rest (LEG-38: the script is read from the git index).
"""
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, serial_ports as SP, shell  # noqa: E402
from dbt.tests.shell_fakes import Bench, Clock, FakeBoard, Reply  # noqa: E402

OLD = SP.PortRecord("/dev/ttyACM0", 0x303A, 0x4DAE, location="3-2:1.0", devnum=5)
FOR = re.compile(r'for n in ([0-9 ]+); do echo "L\$n \$P"; done')
LOGS = re.compile(r"run /sd/apps/test_netmem\.dap logs (\d+) (\d+)")


def _script() -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", ":tests/board/cdc-burst.yaml"],
                          capture_output=True, text=True, check=True).stdout


class _Console:
    def __init__(self):
        self.vars = {}
        self.bursts = []

    def __call__(self, command):
        if command.startswith("P="):
            self.vars["P"] = command[2:]
            return Reply("")
        if not command.startswith("for n in"):
            return Reply("")
        out, rest = [], command
        while rest:
            rest = rest.lstrip("; ")
            m = FOR.match(rest) or LOGS.match(rest)
            assert m, rest
            if m.re is FOR:
                out += [f"L{n} {self.vars['P']}" for n in m.group(1).split()]
            else:
                out += [f"E ({1000 + 55 * i}) test_netmem: burstlog {i}"
                        for i in range(1, int(m.group(1)) + 1)]
            rest = rest[m.end():]
        self.bursts.append(out)
        return Reply("\n".join(out) + "\n")


def test_every_burst_of_cdc_burst_passes_and_holds_a_log_line_between_l01_and_l30(
        monkeypatch, tmp_path):
    script = tmp_path / "cdc-burst.yaml"
    script.write_text(_script())
    clock = Clock()
    console = _Console()
    Bench(monkeypatch, tmp_path, FakeBoard(clock, console), [OLD], clock)
    code = 0
    try:
        cli.main(["shell", "script", str(script)])
    except SystemExit as exc:
        code = exc.code or 0
    assert code == 0
    assert len(console.bursts) == 12
    for burst in console.bursts:
        first = next(i for i, ln in enumerate(burst) if ln.startswith("L01 "))
        last = next(i for i, ln in enumerate(burst) if ln.startswith("L30 "))
        assert any("burstlog" in ln for ln in burst[first + 1:last])
        assert sum(len(ln) + 2 for ln in burst if ln.startswith("L")) > 2048


def test_no_burst_command_exceeds_the_shell_line_limit():
    commands = re.findall(r"^\s*command:\s*(.+)$", _script(), re.M)
    assert any(c.startswith("for n in") for c in commands)
    for c in commands:
        assert shell.check_command(c) is None, c


def test_the_logger_is_never_started_in_the_background():
    assert not re.search(r"run -b \S*test_netmem\S* logs", _script())
