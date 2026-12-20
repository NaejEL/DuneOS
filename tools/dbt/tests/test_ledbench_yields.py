"""ledbench's timed loops must block between batches.

An app task runs at the priority of battery_daemon, so a loop that never blocks starves
IDLE0 and the task watchdog reboots the board. Reads the git index, never the working
tree (LEG-38). The mutation cases prove the checker fails on a loop written the old way.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
SOURCE = "apps/user/ledbench/ledbench.c"

TIMED_LOOP = re.compile(r"^\s*(?:for|while)\s*\(.*\b(?:PIXEL_OPS|reps)\b.*$", re.MULTILINE)
STEP_HELPER = re.compile(r"static\s+uint32_t\s+bench_step\s*\([^)]*\)\s*\{(.*?)\n\}", re.DOTALL)
STEPPED_INDEX = re.compile(r"(\w+)\s*=\s*bench_step\(\1,[^;]*\)\s*\)")


def indexed_source():
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "show", ":" + SOURCE],
                         capture_output=True, check=True)
    return out.stdout.decode()


def violations(src):
    problems = []
    headers = [m.group(0) for m in TIMED_LOOP.finditer(src)]
    if not headers:
        problems.append("no timed loop found")
    for header in headers:
        if not any(call in header for call in ("bench_step(", "usleep(", "nanosleep(")):
            problems.append("timed loop with no sleeping step: " + header.strip())
    helper = STEP_HELPER.search(src)
    if not helper:
        problems.append("no bench_step helper")
        return problems
    body = helper.group(1)
    sleep = re.search(r"\busleep\(\s*(\w+)\s*\)", body)
    if not sleep:
        problems.append("bench_step does not sleep")
    else:
        value = sleep.group(1)
        if not value.isdigit():
            define = re.search(r"#define\s+" + value + r"\s+(\d+)u?\b", src)
            value = define.group(1) if define else "0"
        if int(value) < 1000:
            problems.append("bench_step sleeps less than one tick")
    if not re.search(r"i\s*%\s*every\s*==\s*0", body):
        problems.append("bench_step does not batch")
    stop = body.find("s_elapsed +=")
    pause = body.find("usleep(")
    resume = body.find("s_mark = now_ns()")
    if not (0 <= stop < pause < resume):
        problems.append("the sleep is not taken out of the measured time")
    return problems


def test_the_delivered_source_yields():
    assert violations(indexed_source()) == []


def test_a_figure_covers_at_least_100000_operations():
    match = re.search(r"#define\s+PIXEL_OPS\s+(\d+)u", indexed_source())
    assert match and int(match.group(1)) >= 100000


def test_every_bench_loop_is_stepped():
    # 11 math loops and the effect loop
    assert len(STEPPED_INDEX.findall(indexed_source())) >= 12


MUTATIONS = {
    "loops_do_not_step": lambda s: STEPPED_INDEX.sub(lambda m: m.group(1) + "++)", s),
    "helper_never_sleeps": lambda s: s.replace("usleep(BATCH_SLEEP_US);", ""),
    "sleep_is_counted": lambda s: s.replace("s_mark = now_ns();\n    }", "}"),
    "sub_tick_sleep": lambda s: s.replace("#define BATCH_SLEEP_US 1000u", "#define BATCH_SLEEP_US 10u"),
}


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_the_checker_rejects_a_mutation(name):
    src = indexed_source()
    mutated = MUTATIONS[name](src)
    assert mutated != src
    assert violations(mutated)
