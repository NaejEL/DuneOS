"""The shell's Ctrl-C handling must be caught by test_shell_tty (ADR 087).

Each mutation breaks one guard of the shipped shell_cmds.c: the line brought back after a stop,
the list that ends at the stopped command, the `wait` and the stream that see a stop. The mutated
copy of shell_core is built into test_shell_tty (the full shell and the thin one) and the test must
fail or hang: a mutation that passes means the test is blind there. test_shell_ctrlc, which types the key
at every point of a line, runs after it.
"""
import concurrent.futures
import pathlib
import shutil
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
CORE = ROOT / "apps" / "system" / "shell_core"

# `if (s_sigint) break;` in run_andor and in the thin exec_line is not mutated alone: the next statement is
# also refused by expand_refused() and by the guard before a redirection target is opened, so removing
# the break changes no behaviour. What the tests pin is the outcome (the next target is left untouched),
# and `redirect_opens_after_a_stop` removes the guard that makes the break redundant.
CMDS = "shell_cmds.c"
CORE_C = "shell_core.c"

# name: (file, text, replacement, variants that must catch it)
MUTATIONS = {
    "line_never_restored": (CMDS, "if (stopped || code >= 128) sh_tty_restore();\n            else sh_tty_note();", "(void)stopped;", ("full",)),
    "line_always_restored": (CMDS, "if (stopped || code >= 128) sh_tty_restore();\n            else sh_tty_note();", "sh_tty_restore();", ("full",)),
    "wait_swallows_a_stop": (CMDS, "if (rc == -EINTR && SH_KTTY) { intr = 1; continue; }", "if (rc == -EINTR && SH_KTTY) { continue; }", ("full",)),
    "stream_ignores_a_stop": (CMDS, "if (rc == -EINTR || (!stop && sh_poll_ctrl_c())) {", "if (!stop && sh_poll_ctrl_c()) {", ("full",)),
    "late_stage_not_stopped": (CMDS, "            duneos_child_stop(pid);\n            if (s_stream) stream_stop_all(s_stream);\n", "", ("full", "thin")),
    "no_look_at_the_terminal": (CMDS, "if (!s_sigint && duneos_child_wait_err(0, NULL, NULL, NULL, NULL, NULL, 1) == -EINTR) ctrl_c_seen();", "", ("full", "thin")),
    "line_keeps_the_last_status": (CMDS, "    if (s_sigint) s_status = DUNEOS_CHILD_EXIT_INTR;\n", "", ("full",)),
    "line_not_noted": (CMDS, "            else sh_tty_note();\n", "", ("full",)),
    "redirect_opens_after_a_stop": (CMDS, "        if (s_sigint) { status = 130; break; }\n", "", ("full",)),
    "case_word_cut_runs_on": (CMDS, "    if (s_sigint) { free(cword); s_status = 130; return end < S->n ? end + 1 : end; }\n", "", ("full",)),
}

EXPECTED = {"redirect_opens_after_a_stop": 2}

FLAGS = ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L", "-U_FORTIFY_SOURCE",
         "-D_FORTIFY_SOURCE=3", "-D_DEFAULT_SOURCE", "-Wno-error=format-truncation", "-Wno-unused-function",
         "-Wno-unused-variable", "-Wno-unused-but-set-variable"]


def _build_and_run(work, variant):
    for test, thin in (("test_shell_tty", "-DTTY_THIN"), ("test_shell_ctrlc", "-DCTRLC_THIN")):
        verdict, detail = _one_test(work, variant, test, [thin] if variant == "thin" else [])
        if verdict != "pass":
            break
    return verdict, detail


def _one_test(work, variant, test, extra):
    exe = work / f"{test}_{variant}"
    cc = subprocess.run(
        ["gcc", *FLAGS, *extra, f"-I{work / 'core'}", f"-I{HOST}", f"-I{ROOT / 'sdk' / 're' / 'include'}",
         f"-I{ROOT / 'kernel' / 'duneos_kernel' / 'include'}", str(HOST / f"{test}.c"),
         str(HOST / "shell_stubs.c"), str(ROOT / "sdk" / "re" / "glob.c"), "-o", str(exe)],
        capture_output=True, text=True)
    if cc.returncode != 0:
        return "build", cc.stderr[-500:]
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120,
                             env={"TMPDIR": str(work)})
    except subprocess.TimeoutExpired:
        return "hang", ""
    return ("pass" if run.returncode == 0 else "fail"), run.stdout[-300:]


def _one(base, name):
    work = base / name
    shutil.copytree(CORE, work / "core")
    if name != "baseline":
        fname, old, new, _variants = MUTATIONS[name]
        path = work / "core" / fname
        text = path.read_text()
        assert text.count(old) == EXPECTED.get(name, 1), f"{name}: the mutated text is not in {fname} exactly once"
        path.write_text(text.replace(old, new))
    return {v: _build_and_run(work, v) for v in ("full", "thin")}


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("shell_tty_mut")
    names = ["baseline", *sorted(MUTATIONS)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
        return dict(zip(names, pool.map(lambda n: _one(base, n), names)))


def test_the_shipped_shell_passes_its_host_test(results):
    for variant, (verdict, detail) in results["baseline"].items():
        assert verdict == "pass", f"{variant}: {detail}"


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_a_broken_shell_is_caught(results, name):
    for variant in MUTATIONS[name][3]:
        verdict, detail = results[name][variant]
        assert verdict in ("fail", "hang"), f"{name} was not caught in the {variant} shell ({verdict}): {detail}"
