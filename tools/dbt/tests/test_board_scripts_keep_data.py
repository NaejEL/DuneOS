"""A board script gives back the configuration it finds under /data.

net_svc_ac33_order.yaml and net_svc_ac34_killloop.yaml wrote /data/hostapd/hostapd.conf and removed it
at the end: on 2026-12-25 that erased the access point set up by hand on a bench board. A script that
writes a file of a folder of /data puts the one it finds aside first, and moves it back last.
"""
import re
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]
WRITES = re.compile(r"(?<!>)>\s*(/data/[\w.-]+/\S+)")
REMOVES = re.compile(r"\brm\s+(?:-\w+\s+)*(/data/[\w.-]+/\S+)")


def keep(path):
    return f"[ -e {path}.keep ] || mv {path} {path}.keep"


def give_back(path):
    return f"[ -e {path}.keep ] && mv {path}.keep {path}"


def commands(steps):
    for step in steps or []:
        if step.get("kind") == "run":
            yield step["command"]
        elif step.get("kind") == "repeat":
            yield from commands(step["steps"])


def problems(steps):
    cmds = list(commands(steps))
    touched = {}
    for i, c in enumerate(cmds):
        for m in list(WRITES.finditer(c)) + list(REMOVES.finditer(c)):
            if not m.group(1).endswith(".keep"):
                first, _ = touched.get(m.group(1), (i, i))
                touched[m.group(1)] = (first, i)
    out = []
    for path, (first, last) in touched.items():
        if keep(path) not in cmds[:first]:
            out.append(f"{path}: not put aside before it is written")
        if give_back(path) not in cmds[last + 1:]:
            out.append(f"{path}: not given back at the end")
    return out


# The first writes the file, the orchestrator uses the board, the second removes it.
PAIRS = {"net_svc_ac31_ap.yaml": "net_svc_ac31_after.yaml"}
# The password file is never copied nor removed: the first renames the board's own, a marker says which
# one is in place, the second renames it back.
SHADOW = ("telnet-login-01.yaml", "telnet-login-01-after.yaml")


def test_the_password_file_is_renamed_and_renamed_back():
    first, after = (list(commands(yaml.safe_load((ROOT / "tests/board" / n).read_text(encoding="utf-8"))["steps"]))
                    for n in SHADOW)
    away = next(i for i, c in enumerate(first) if c.endswith("mv /data/etc/shadow /data/etc/shadow.owner"))
    write = next(i for i, c in enumerate(first) if re.search(r"> /data/etc/shadow$", c))
    assert away < write
    assert any(c.endswith("mv /data/etc/shadow.owner /data/etc/shadow") for c in after)


def test_every_board_script_gives_back_what_it_finds_under_data():
    bad = {}
    for f in sorted((ROOT / "tests/board").glob("*.yaml")):
        if f.name in PAIRS.values() or f.name in SHADOW:
            continue
        steps = yaml.safe_load(f.read_text(encoding="utf-8")).get("steps")
        if f.name in PAIRS:
            steps = steps + yaml.safe_load(f.with_name(PAIRS[f.name]).read_text(encoding="utf-8"))["steps"]
        p = problems(steps)
        if p:
            bad[f.name] = p
    assert not bad, bad


def test_a_script_that_overwrites_or_removes_a_file_is_caught():
    f = "/data/hostapd/hostapd.conf"
    run = lambda *cs: [{"kind": "run", "command": c} for c in cs]
    assert len(problems(run(f"echo a > {f}", f"rm {f}"))) == 2
    assert len(problems(run(f"rm {f}"))) == 2
    assert problems(run(keep(f), f"echo a > {f}", f"rm {f}", give_back(f))) == []
    assert problems(run(keep(f), f"echo a > {f}", give_back(f), f"rm {f}"))
    assert problems(run("echo a > /data/r05_a", "rm /data/r05_a")) == []
