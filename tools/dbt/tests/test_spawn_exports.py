"""POSIX-05 - processes the nommu way: the exports, the one-channel rule, the
frozen shell prototypes, the ABI history, the inventory and the board app.

Everything is read from the git index (LEG-38). The behaviour is the host suites
`test_spawn_status`, `test_spawn_args`, `test_spawn_actions` and `test_child_wait`,
and the board app `test_spawn`; this file holds the repository-level gates.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, libclayout, posix_inventory as P, symcheck  # noqa: E402

SYMBOLS_C = symcheck.SYMBOLS_C
SUPERVISOR_H = "kernel/duneos_kernel/include/duneos/supervisor.h"
ABI_H = "kernel/duneos_kernel/include/duneos/abi.h"

KERNEL_EXPORTS = ("getpid", "getppid", "waitpid", "duneos_spawn")
SPAWN_NAMES = (
    "posix_spawn", "posix_spawnp",
    "posix_spawn_file_actions_init", "posix_spawn_file_actions_destroy",
    "posix_spawn_file_actions_addopen", "posix_spawn_file_actions_adddup2",
    "posix_spawn_file_actions_addclose",
    "posix_spawnattr_init", "posix_spawnattr_destroy",
    "posix_spawnattr_getflags", "posix_spawnattr_setflags",
    "posix_spawnattr_getpgroup", "posix_spawnattr_setpgroup",
    "posix_spawnattr_getschedparam", "posix_spawnattr_setschedparam",
    "posix_spawnattr_getschedpolicy", "posix_spawnattr_setschedpolicy",
    "posix_spawnattr_getsigdefault", "posix_spawnattr_setsigdefault",
    "posix_spawnattr_getsigmask", "posix_spawnattr_setsigmask", "wait",
)
EXIT_NAMES = ("exit", "_exit", "_Exit")
CHILD_PROTOTYPES = (
    "int duneos_child_spawn(const char *path, int *pid);",
    "int duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out);",
    "int duneos_child_wait(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,\n"
    "                      uint32_t timeout_ms);",
    "int duneos_child_stop(int pid);",
)


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def libdune_texts():
    names = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "libdune/src"],
                           capture_output=True, check=True, text=True).stdout.split()
    return {n: blob(n) for n in names if n.endswith(".c")}


def committed_rows():
    rows = {}
    for line in blob(P.PAGE).splitlines():
        if line.startswith("| `"):
            cells = [c.strip() for c in re.split(r"(?<!\\) \| ", line.strip("| "))]
            rows[cells[0].strip("`")] = cells
    return rows


def sym_rows(text):
    return {m.group(2): m.group(1)
            for m in re.finditer(r'^\s*(SYM_P|SYM)\("([^"]+)"', text, re.M)}


# AC1 -------------------------------------------------------------------------

def test_the_new_exports_are_plain_rows_with_no_permission_bit():
    rows = sym_rows(blob(SYMBOLS_C))
    for name in KERNEL_EXPORTS:
        assert rows.get(name) == "SYM", (name, rows.get(name))


def test_a_name_has_one_channel_the_app_libdune_or_the_kernel():
    exported = symcheck.exported_names(blob(SYMBOLS_C))
    texts = libdune_texts()
    for name in SPAWN_NAMES + EXIT_NAMES:
        assert name not in exported, name
        files = [f for f, t in texts.items() if name in P.libdune_defs({f: t})]
        assert len(files) == 1, (name, files)
    for name in KERNEL_EXPORTS:
        assert all(name not in P.libdune_defs({f: t}) for f, t in texts.items()), name


def test_the_four_shell_prototypes_are_unchanged():
    head = blob(SUPERVISOR_H)
    for proto in CHILD_PROTOTYPES:
        assert proto in head, proto


def test_the_abi_stays_in_the_series_and_the_history_names_the_spawn_exports():
    abi = blob(ABI_H)
    assert len(re.findall(r"#define DUNEOS_ABI_VERSION\s+[12][0-9]\b", abi)) == 1
    assert re.search(r'#define DUNEOS_VERSION_STRING\s+"\d+\.[12]\d\.\d+"', abi)
    paragraph = abi[abi.index("v10: POSIX-03..06"):abi.index("DUNEOS_VERSION_STRING is")]
    for name in ("POSIX-05", "getpid", "getppid", "waitpid", "duneos_spawn"):
        assert name in paragraph, name


def test_the_api_table_and_the_slot_info_are_untouched():
    api = blob("kernel/duneos_kernel/include/duneos/api.h")
    for name in ("spawn", "waitpid", "getpid"):
        assert name not in api, name
    info = blob("kernel/duneos_kernel/include/duneos/slot_info.h")
    body = info[info.index("typedef struct {\n    char"):]
    body = body[:body.index("} duneos_slot_info_t;")]
    last = body.rstrip().splitlines()[-1].split("/*")[0].split()
    assert last == ["uint32_t", "restart_count;"]


# AC2 -------------------------------------------------------------------------

def test_the_inventory_has_no_absent_row_in_the_spawn_group():
    rows = committed_rows()
    spawn = [n for n, c in rows.items() if c[1] == "POSIX_SPAWN"]
    assert len(spawn) == 25
    for name in spawn:
        assert rows[name][4] in ("provided", "partial"), name
    for name in EXIT_NAMES:
        assert rows[name][4] == "provided", name
    for name in ("getpid", "getppid"):
        assert rows[name][4] == "provided", name


def test_every_partial_spawn_row_names_its_restriction():
    rows = committed_rows()
    for name, cells in rows.items():
        if cells[1] == "POSIX_SPAWN" and cells[4] == "partial":
            assert len(cells[8]) > 10, name
    assert "0 to 2" in rows["posix_spawn"][8] or "0 to 2" in rows["posix_spawn_file_actions_addopen"][8]
    assert "flag other than 0" in rows["posix_spawn"][8]


def test_the_profile_lists_getppid_and_wait():
    profile = blob("tools/dbt/posix_profile.yaml")
    block = profile[profile.index("unit: POSIX_SPAWN"):profile.index("unit: BSD_SOCKETS")]
    assert "[wait, waitpid]" in block
    assert "[getpid, getppid]" in block


def test_the_page_is_not_stale():
    try:
        cli.main(["posix", "--check"])
    except SystemExit as exc:
        assert exc.code in (None, 0)


# The status word ---------------------------------------------------------------

def test_the_status_encoding_is_the_one_the_app_libc_decodes():
    core = blob("kernel/duneos_kernel/src/spawn_core.c")
    assert "(code & 0xff) << 8" in core
    assert "duneos_exit_signal(code) & 0x7f" in core


def test_the_exit_codes_the_status_maps_are_the_kernel_ones():
    rec = json.loads(blob(libclayout.RECORD))["app"]["values"]
    core = blob("kernel/duneos_kernel/src/spawn_core.c")
    for code, sig in ((130, "SIGINT"), (143, "SIGTERM"), (137, "SIGKILL")):
        assert code == 128 + rec[sig], sig
        assert re.search(r"case %d:\s+return %s;" % (code, sig), core), code


def test_the_supervisor_hands_the_forced_flag_to_the_record():
    sup = blob("kernel/duneos_kernel/src/supervisor.c")
    assert "duneos_child_finish_ex(&s_children, slot, slot_gen, code, msg.forced," in sup


# The launch path ----------------------------------------------------------------

def test_every_launch_takes_its_pid_from_the_one_counter():
    sup = blob("kernel/duneos_kernel/src/supervisor.c")
    assert "slot->pid = child ? child->pid : duneos_child_alloc_pid(&s_children);" in sup
    table = blob("kernel/duneos_kernel/src/child_table.c")
    assert "t->next_pid = DUNEOS_PID_BOOT + 1;" in table


def test_the_kernel_writes_the_per_pid_argument_file_itself():
    sup = blob("kernel/duneos_kernel/src/supervisor.c")
    body = sup[sup.index("static int child_args_write"):sup.index("static int child_spawn_common")]
    assert "duneos_child_args_name(pid, name, sizeof(name))" in body
    assert "fs_perm" not in body
    assert "unlink(name)" in body


def test_a_spawn_refusal_releases_what_it_took():
    sup = blob("kernel/duneos_kernel/src/supervisor.c")
    body = sup[sup.index("static int child_spawn_common"):sup.index("int duneos_child_spawn_piped")]
    fail = body[body.index("if (rc != 0) {"):]
    for step in ("duneos_child_abort(c)", "unlink(args)", "child_ext_free(x)"):
        assert step in fail, step


def test_the_reads_and_writes_of_the_standard_streams_ask_the_route():
    for path in ("kernel/duneos_kernel/src/symbols.c", "kernel/duneos_kernel/src/api.c"):
        text = blob(path)
        assert "duneos_supervisor_child_stdio(&fd, false)" in text, path
        assert "duneos_supervisor_child_stdio(&fd, true)" in text, path


# The board app -------------------------------------------------------------------

def test_the_board_app_is_a_test_app_with_the_permissions_it_needs():
    yaml = blob("apps/user/test_spawn/duneos.yaml")
    assert re.search(r"^permissions:\s*96\b", yaml, re.M)
    assert "name: test_spawn" in yaml
    src = blob("apps/user/test_spawn/test_spawn.c")
    for name in ("posix_spawnp", "waitpid", "WNOHANG", "adddup2", "addopen", "addclose"):
        assert name in src, name
    assert '"%s: %d checks, %d failed' in src
