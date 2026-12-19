"""RADIO-FOLLOWUP-01: on a board with no receiver the infrared app carries no learn path.

The CardPuter's exec pool could not hold `infrared` next to the resident boot set; the
learn code, the decoders it calls and the capture buffers are only reachable when the
board declares a receiver (DUNEOS_IR_HAS_RX). Measured with `dbt build` on the CardPuter:
exec 28836 B -> 24412 B. The source is read from the git index (LEG-38).
"""

import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
GUARD = "DUNEOS_IR_HAS_RX"
RX_ONLY = ("ir_decode(", "ir_file_record_parsed(", "ir_file_record_raw(", "learn_start_rx(",
           "s_capframe", "s_cap.", "&s_cap", "LIRC_SET_REC_TIMEOUT")


def _source():
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", ":apps/user/infrared/infrared.c"],
                          capture_output=True, text=True, check=True).stdout


def _guarded_lines(text):
    """(line number, text, inside an `#if DUNEOS_IR_HAS_RX` arm) for each line."""
    stack = []
    for n, line in enumerate(text.splitlines(), 1):
        s = line.strip()
        if s.startswith("#if"):
            stack.append(s == f"#if {GUARD}")
        elif s.startswith("#else") and stack:
            stack[-1] = False
        elif s.startswith("#endif") and stack:
            stack.pop()
        yield n, line, any(stack)


def test_receive_only_code_is_inside_the_receiver_guard():
    stray = [(n, line.strip()) for n, line, inside in _guarded_lines(_source())
             if not inside and any(tok in line for tok in RX_ONLY)
             and not line.strip().startswith(("/*", "*", "//", "#define", "#include"))]
    assert stray == []


def test_headless_learn_still_answers_on_a_board_with_no_receiver():
    text = _source()
    assert "error: no receiver (%d)" in text
    assert text.count("static int headless_learn(int seconds)") == 2
