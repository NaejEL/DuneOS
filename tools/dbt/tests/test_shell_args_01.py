"""SHELL-ARGS-01: the shell never launches a bin whose arguments it could not
write. Structure read from the git index (never the working tree, never a
gitignored artefact); behaviour is covered by the host C suites."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SHELL = "apps/system/shell_core/shell_cmds.c"
LAUNCHERS = ("child_start",)
SPAWNS = ("duneos_child_spawn_piped(", "duneos_supervisor_launch(")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_text(path):
    return _git("show", f":{path}")


def _body(src, name):
    m = re.search(rf"^static[^\n;]*\b{name}\([^;{{]*\)\s*\{{", src, flags=re.M)
    assert m, f"{name} not found"
    depth, i = 1, m.end()
    while depth and i < len(src):
        depth += {"{": 1, "}": -1}.get(src[i], 0)
        i += 1
    return src[m.end():i - 1]


def test_every_writer_call_uses_its_result():
    src = _tracked_text(SHELL)
    calls = re.findall(r"^(.*\bpass_exec_args\()", src, flags=re.M)
    sites = [c for c in calls if not c.lstrip().startswith(("static", "*"))]
    # SHELL_OLD (the unchanged SCRIPT-01 build) carries its own copy of launch_upstream
    # and run_pipeline's launches; every copy is checked below, each build has one per launcher.
    assert len(sites) >= len(LAUNCHERS)
    assert len(re.findall(r"\bpass_exec_args\($", src.split("#ifdef SHELL_OLD")[0], flags=re.M)) <= len(LAUNCHERS)
    for c in sites:
        assert re.search(r"=\s*pass_exec_args\($|\bif\s*\(\s*pass_exec_args\($", c.strip()), c
    assert "write_exec_args(" not in src


def test_launch_upstream_starts_its_stage_through_child_start():
    src = _tracked_text(SHELL)
    for m in re.finditer(r"^static[^\n;]*\blaunch_upstream\(", src, flags=re.M):
        body = src[m.end():src.index("\n}\n", m.end())]
        assert "child_start(" in body
        assert not any(s in body for s in SPAWNS)


def test_launchers_write_args_first_and_return_before_spawning():
    src = _tracked_text(SHELL)
    for name in LAUNCHERS:
        body = _body(src, name)
        w = body.index("pass_exec_args(")
        spawns = [body.index(s) for s in SPAWNS if s in body]
        assert spawns, name
        assert w < min(spawns), name
        between = body[w:min(spawns)]
        assert "return" in between, f"{name}: a failed write must return before the launch"


def test_no_unchecked_write_into_the_args_fd():
    src = _tracked_text(SHELL)
    for line in src.splitlines():
        if "s_args_fd" in line and "write(" in line:
            assert line.strip().startswith("return"), line
    header = _tracked_text("apps/system/shell_core/shell_exec_args.h")
    for line in header.splitlines():
        if "io->write(" in line:
            assert "=" in line, line


def _base():
    for ref in ("main", "origin/main"):
        try:
            return _git("merge-base", "HEAD", ref).strip()
        except subprocess.CalledProcessError:
            continue
    return None


def _exports(text):
    """What a built app sees of each row: the exported name and the permission it needs.
    The kernel function behind the name is the kernel's own business."""
    out = []
    for ln in text.splitlines():
        m = re.match(r"\s*SYM(_P)?\((.*)\)\s*,?", ln)
        if m:
            args = [a.strip() for a in m.group(2).split(",")]
            out.append((args[0], args[-1] if m.group(1) else None))
    return out


def test_symbol_table_changes_only_with_an_abi_bump():
    abi = "kernel/duneos_kernel/include/duneos/abi.h"
    symbols = "kernel/duneos_kernel/src/symbols.c"
    version = re.search(r"#define DUNEOS_ABI_VERSION\s+(\d+)", _tracked_text(abi))
    assert version
    base = _base()
    if base is None:
        assert _exports(_tracked_text(symbols))
        return
    old_abi = _git("show", f"{base}:{abi}")
    old_version = re.search(r"#define DUNEOS_ABI_VERSION\s+(\d+)", old_abi).group(1)
    if old_version != version.group(1):
        # A branch that bumps the ABI declares its symbol-table change there.
        assert int(version.group(1)) > int(old_version)
        return
    assert _exports(_git("show", f"{base}:{symbols}")) == _exports(_tracked_text(symbols))


def test_exports_see_a_name_or_a_permission_change_and_not_a_new_wrapper():
    row = '    SYM_P("unlink", duneos_unlink, DUNEOS_PERM_FS_WRITE),'
    plain = '    SYM("lseek", duneos_lseek),'
    base = _exports(f"{row}\n{plain}")
    assert len(base) == 2
    assert _exports(f"{row}\n{plain}".replace("duneos_", "guarded_")) == base
    assert _exports(f"{row}\n{plain}".replace('"lseek"', '"lseek64"')) != base
    assert _exports(f"{row}\n{plain}".replace("FS_WRITE", "FS_READ")) != base
    assert _exports(plain) != base
    assert _exports('    SYM_P("lseek", duneos_lseek, DUNEOS_PERM_FS_READ),\n' + row)[::-1] != base
