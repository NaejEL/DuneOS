"""SCRIPT-04: the script interpreter has one copy. `sh` and the five shells
include the same shell_cmds.c; no app carries a second definition of an
interpreter function. Read from the git index (never the working tree)."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

ONCE = ("ctrl_exec", "ctrl_case", "call_func", "frame_push", "script_exec", "read_script",
        "subst_append", "arith_factor", "run_subshell", "sub_push", "jobs_pump", "cmd_wait",
        "shell_paren_end")
SHARED = ("run_pipeline", "expand_words", "dispatch")


def _tracked(pattern_dir):
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", pattern_dir],
                         capture_output=True, text=True, check=True).stdout.split()
    return [f for f in out if f.endswith((".c", ".h"))]


def _text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _defs(name, files):
    pat = re.compile(rf"^(?:static\s+|inline\s+|__attribute__\(\([^)]*\)\)\s+)*"
                     rf"[A-Za-z_][\w\s\*]*?\b{name}\s*\([^;{{]*\)\s*\{{", flags=re.M)
    return [f for f in files if pat.search(_text(f))]


def test_each_interpreter_function_is_defined_in_one_file():
    files = _tracked("apps")
    for name in ONCE:
        assert len(_defs(name, files)) == 1, name


def test_sh_defines_none_of_the_shared_pipeline_functions():
    for name in SHARED:
        assert _defs(name, _tracked("apps/system/bin/sh")) == [], name


def test_the_sh_manifest():
    m = _text("apps/system/bin/sh/duneos.yaml")
    assert re.search(r"^name:\s*sh\s*$", m, flags=re.M)
    assert re.search(r"^permissions:\s*32767\s*$", m, flags=re.M)
    heap = re.search(r"^heap_size:\s*(\d+)", m, flags=re.M)
    assert heap is None or int(heap.group(1)) == 0
    assert int(re.search(r"^stack_size:\s*(\d+)", m, flags=re.M).group(1)) <= 11264
