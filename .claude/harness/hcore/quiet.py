# Bounded command output (issue #12, lever 2): `harness.py quiet -- <command>`.
#
# A test or build command can print thousands of lines, and every line an agent reads is re-read at
# each of its later turns. The full output goes to .harness/runs/quiet-<timestamp>.log; the agent gets
# the exit code, the lines that look like failures, the last lines, and the path of the log.

from __future__ import annotations

import re
import subprocess
from datetime import datetime
from pathlib import Path
from typing import Any, Dict, List, Sequence

from . import runs

FAILURE = re.compile(r"(FAIL|ERROR|Error|error[:\[]|Traceback|AssertionError|assert |panicked|Exception|"
                     r"BUILD FAILED|not ok |✗|✕)")
MAX_FAILURES = 40
TAIL = 20
MAX_LINE = 300


def run(root: Path, command: Sequence[str], now: datetime = None) -> Dict[str, Any]:
    """Runs `command` (one argument: a shell string; several: an argv) in `root`, output to the log."""
    root = Path(root).resolve()
    folder = root / runs.RUNS_DIR
    folder.mkdir(parents=True, exist_ok=True)
    log = folder / ("quiet-%s.log" % (now or datetime.now()).strftime("%Y%m%d-%H%M%S-%f"))
    shell = len(command) == 1
    with open(log, "wb") as out:
        try:
            code = subprocess.run(command[0] if shell else list(command), shell=shell, cwd=str(root),
                                  stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT).returncode
        except OSError as exc:
            out.write(("could not run the command: %s\n" % exc).encode("utf-8"))
            code = 127
    lines = log.read_bytes().decode("utf-8", "replace").splitlines()
    failures: List[str] = [ln[:MAX_LINE] for ln in lines if FAILURE.search(ln)]
    return {"exit_code": code, "log": str(log), "lines": len(lines),
            "failures": failures[:MAX_FAILURES], "failures_total": len(failures),
            "tail": [ln[:MAX_LINE] for ln in lines[-TAIL:]]}
