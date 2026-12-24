"""STOP-FORCE-01 (AC8): every export meets a stop in a declared way, and the kernel deletes a task only after the check.

`kernel/duneos_kernel/src/section_classes.txt` gives each SYM(...) row of `symbols.c` and
each function of `duneos_api_t` a class: `section` (the call runs in a kernel section and
names where), `wait` (a wait that owns nothing) or `pure`. This fails when

* an export or an api.h function has no class, or a class names something that is gone;
* a `section` entry does not go through a section where it says it does;
* a file system, `/dev` or socket call is classed `pure`;
* supervisor code deletes a task or thread without the section check.

Each failure is proven on a copy of the text with the defect put in, so the checks are
known to fail on the code they guard. Reads the git index, never the working tree.
"""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]

SRC = "kernel/duneos_kernel/src/"
INC = "kernel/duneos_kernel/include/duneos/"
CLASSES = SRC + "section_classes.txt"
SYMBOLS = SRC + "symbols.c"
API_H = INC + "api.h"
SUPERVISOR = SRC + "supervisor.c"
VFS_SOCKET = SRC + "vfs/vfs_socket.c"
VFS_DEV = SRC + "vfs_dev.c"
VFS_FILES = (INC + "vfs_dispatch.h", SRC + "vfs/vfs_dispatch.c", SRC + "vfs/vfs_fdtable.c")

WATCHED = {CLASSES, SYMBOLS, API_H, SUPERVISOR, VFS_SOCKET, VFS_DEV, *VFS_FILES,
           SRC + "api.c", SRC + "drivers/net/drv_wifi.c"}

# The /dev drivers whose read or write waits for a peer and owns nothing meanwhile, so /dev
# opens no kernel section around it. Every other driver's read and write run in one.
OUTSIDE_A_SECTION = {"read_waits": {SRC + "drivers/drv_shellpipe.c"},
                     "write_waits": {SRC + "drivers/drv_shellpipe.c"}}

CLASS_NAMES = {"section", "wait", "pure"}
VIA_KINDS = {"vfs", "sock", "svlock", "wrap"}

FS_AND_SOCKET = set("""open close read write lseek fstat stat unlink rename dup dup2 fcntl dprintf ioctl
opendir readdir closedir mkdir rmdir socket bind listen accept connect send recv sendto recvfrom
setsockopt getsockopt shutdown getsockname getpeername sendmsg recvmsg getaddrinfo freeaddrinfo""".split())

SECTION_TOKENS = ("DUNEOS_SECTION(", "duneos_supervisor_io_enter(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _show(path: str) -> str:
    return _git("show", f":{path}")


@pytest.fixture(scope="module")
def tree() -> dict[str, str]:
    paths = set(WATCHED)
    paths.update(line for line in _git("ls-files", SRC + "drivers").splitlines()
                 if line.endswith(".c"))
    return {p: _show(p) for p in sorted(paths)}


def _strip_c(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def exports(files: dict[str, str]) -> list[str]:
    return re.findall(r'\bSYM(?:_P)?\("([A-Za-z0-9_]+)"', _strip_c(files[SYMBOLS]))


def api_fields(files: dict[str, str]) -> list[str]:
    return ["api:" + f for f in re.findall(r"\(\*\s*([A-Za-z_0-9]+)\s*\)\s*\(", _strip_c(files[API_H]))]


def parse_classes(text: str) -> tuple[dict[str, tuple[str, list[str]]], list[str]]:
    table, problems = {}, []
    for no, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) < 2 or parts[0] not in CLASS_NAMES:
            problems.append(f"section_classes.txt:{no}: not `<class> <name> [via]`: {raw!r}")
            continue
        cls, name, via = parts[0], parts[1], parts[2:]
        if name in table:
            problems.append(f"section_classes.txt:{no}: {name} is classed twice")
        if cls == "section" and (not via or via[0] not in VIA_KINDS):
            problems.append(f"section_classes.txt:{no}: {name} is a section but names no way ({via})")
        if cls != "section" and via:
            problems.append(f"section_classes.txt:{no}: {name} is not a section and names a way")
        table[name] = (cls, via)
    return table, problems


def function_body(text: str, name: str) -> str | None:
    for m in re.finditer(r"\b%s\s*\([^;{}]*\)\s*\{" % re.escape(name), _strip_c(text)):
        body = _strip_c(text)[m.start():]
        end = body.find("\n}\n")
        return body[: end + 3] if end >= 0 else body
    return None


def _wrap_problems(name: str, via: list[str], files: dict[str, str]) -> list[str]:
    if len(via) != 2 or ":" not in via[1]:
        return [f"{name}: `wrap` needs <file>:<function>"]
    rel, fn = via[1].split(":", 1)
    path = SRC + rel
    if path not in files:
        return [f"{name}: {path} is not read by this test"]
    body = function_body(files[path], fn)
    if body is None:
        return [f"{name}: {fn} is not defined in {path}"]
    if not any(tok in body for tok in SECTION_TOKENS):
        return [f"{name}: {fn} in {path} does not go through a kernel section"]
    return []


def _vfs_problems(files: dict[str, str]) -> list[str]:
    bad = []
    counts = {p: _strip_c(files[p]).count("duneos_vfs_section_begin(") for p in VFS_FILES}
    for path, need in zip(VFS_FILES, (7, 9, 1)):
        if counts[path] < need:
            bad.append(f"vfs: {path} opens {counts[path]} sections, {need} calls need one")
    if "duneos_vfs_section_enter_hook = duneos_supervisor_io_enter" not in files[SUPERVISOR]:
        bad.append("vfs: the supervisor does not install the section hooks")
    return bad


def _devfs_problems(files: dict[str, str]) -> list[str]:
    bad = []
    for fn, flag in (("devfs_read", "read_waits"), ("devfs_write", "write_waits")):
        body = function_body(files[VFS_DEV], fn)
        if body is None:
            bad.append(f"devfs: {fn} is not defined in vfs_dev.c")
        elif f"!f->drv->{flag}" not in body or "duneos_vfs_section_begin(" not in body:
            bad.append(f"devfs: {fn} does not open a section unless the driver sets {flag}")
    for flag, allowed in OUTSIDE_A_SECTION.items():
        users = {p for p, text in files.items()
                 if p.startswith(SRC + "drivers/") and
                 re.search(r"\.%s\s*=\s*true" % flag, _strip_c(text))}
        bad += [f"devfs: {p} sets {flag}, which runs its calls outside every section"
                for p in sorted(users - allowed)]
        bad += [f"devfs: {p} no longer sets {flag}" for p in sorted(allowed - users)]
    return bad


def _sock_problems(files: dict[str, str]) -> list[str]:
    text = _strip_c(files[VFS_SOCKET])
    defined = set(re.findall(r"#define\s+lwip_(\w+)\(\.\.\.\)\s+DUNEOS_SECTION\(lwip_\1\(__VA_ARGS__\)\)", text))
    code = re.sub(r"#define[^\n]*", "", text)
    called = set(re.findall(r"\blwip_(\w+)\(", code))
    explicit = {"getaddrinfo", "freeaddrinfo", "socket_dbg_get_socket"}
    bad = [f"sock: lwip_{n}() is called in vfs_socket.c outside a kernel section"
           for n in sorted(called - defined - explicit)]
    for fn in ("duneos_sock_getaddrinfo", "duneos_sock_freeaddrinfo"):
        body = function_body(files[VFS_SOCKET], fn)
        if body is None or "duneos_supervisor_io_enter(" not in body:
            bad.append(f"sock: {fn} does not open a kernel section")
    return bad


def _svlock_problems(files: dict[str, str]) -> list[str]:
    text = _strip_c(files[SUPERVISOR])
    raw = text.count("osal_mutex_lock(s_lock)")
    if "static inline void sv_lock(void)" not in text or raw != 1:
        return [f"svlock: supervisor.c takes its lock {raw} time(s) outside sv_lock()"]
    return []


def class_problems(files: dict[str, str]) -> list[str]:
    table, bad = parse_classes(files[CLASSES])
    wanted = exports(files) + api_fields(files)
    bad += [f"{n}: has no class in section_classes.txt" for n in wanted if n not in table]
    bad += [f"{n}: is classed but is neither an export nor an api.h function"
            for n in table if n not in set(wanted)]
    for name, (cls, _via) in table.items():
        base = name[4:] if name.startswith("api:") else name
        if cls == "pure" and base in FS_AND_SOCKET:
            bad.append(f"{name}: a file system, /dev or socket call is never pure")
    return bad


def section_problems(files: dict[str, str]) -> list[str]:
    table, _ = parse_classes(files[CLASSES])
    bad, kinds = [], set()
    for name, (cls, via) in table.items():
        if cls != "section" or not via:
            continue
        kinds.add(via[0])
        if via[0] == "wrap":
            bad += _wrap_problems(name, via, files)
    if "vfs" in kinds:
        bad += _vfs_problems(files)
        bad += _devfs_problems(files)
    if "sock" in kinds:
        bad += _sock_problems(files)
    if "svlock" in kinds:
        bad += _svlock_problems(files)
    return bad


def delete_problems(supervisor_text: str) -> list[str]:
    text = _strip_c(supervisor_text)
    bad = []
    for m in re.finditer(r"\bosal_task_delete\(([^)]*)\)", text):
        if m.group(1).strip() == "NULL":
            continue
        start = text.rfind("\n{\n", 0, m.start())
        before = text[start:m.start()]
        line = text.count("\n", 0, m.start()) + 1
        # Stop (OSAL C20), check against the sections, resume on a refusal, delete: in that
        # order, on the stretch after the last stop.
        stop_at = before.rfind("osal_task_suspend(")
        if stop_at < 0:
            bad.append(f"supervisor.c: a task is deleted without being stopped first (line {line})")
            continue
        after_stop = before[stop_at:]
        check = re.search(r"forced_exit_commit\(|duneos_stop_state_commit\(|"
                          r"duneos_thread_reg_commit_victim\(", after_stop)
        if not check:
            bad.append(f"supervisor.c: a task is deleted without the section check after the stop "
                       f"(line {line})")
        elif "osal_task_resume(" not in after_stop[check.end():]:
            bad.append(f"supervisor.c: a refused stop does not resume the task (line {line})")
    return bad


def test_every_export_and_api_function_has_a_class(tree):
    assert class_problems(tree) == []


def test_every_section_entry_goes_through_a_section(tree):
    assert section_problems(tree) == []


def test_supervisor_code_deletes_a_task_only_after_the_check(tree):
    assert delete_problems(tree[SUPERVISOR]) == []
    assert len(re.findall(r"\bosal_task_delete\(", tree[SUPERVISOR])) >= 3


def test_no_file_system_or_socket_call_is_classed_pure(tree):
    table, _ = parse_classes(tree[CLASSES])
    for name in FS_AND_SOCKET:
        assert table[name][0] != "pure", name
        assert table["api:" + name][0] != "pure" if "api:" + name in table else True, name


def test_the_classes_have_the_shape_the_checker_reads(tree):
    table, bad = parse_classes(tree[CLASSES])
    assert bad == []
    assert len(table) >= 280


def test_a_missing_class_is_found(tree):
    files = dict(tree)
    files[CLASSES] = "\n".join(line for line in tree[CLASSES].splitlines()
                               if not line.startswith("section duneos_fs_info ")) + "\n"
    assert any("duneos_fs_info: has no class" in p for p in class_problems(files))


def test_a_stale_class_is_found(tree):
    files = dict(tree)
    files[CLASSES] = tree[CLASSES] + "pure no_such_export\n"
    assert any("no_such_export" in p for p in class_problems(files))


def test_a_socket_call_classed_pure_is_found(tree):
    files = dict(tree)
    files[CLASSES] = tree[CLASSES].replace("section bind sock", "pure bind")
    assert any("bind: a file system" in p for p in class_problems(files))


def test_a_wrapper_with_no_section_is_found(tree):
    files = dict(tree)
    files[SYMBOLS] = tree[SYMBOLS].replace("return DUNEOS_SECTION(duneos_fs_info(path, total, freeb));",
                                          "return duneos_fs_info(path, total, freeb);")
    assert files[SYMBOLS] != tree[SYMBOLS]
    assert any("sec_fs_info" in p for p in section_problems(files))


def test_a_wifi_call_with_no_section_is_found(tree):
    path = SRC + "drivers/net/drv_wifi.c"
    files = dict(tree)
    files[path] = tree[path].replace("return DUNEOS_SECTION(wifi_scan_impl(out, max));",
                                    "return wifi_scan_impl(out, max);")
    assert files[path] != tree[path]
    assert any("duneos_wifi_scan" in p for p in section_problems(files))


def test_a_socket_call_outside_a_section_is_found(tree):
    files = dict(tree)
    files[VFS_SOCKET] = tree[VFS_SOCKET].replace(
        "#define lwip_bind(...) DUNEOS_SECTION(lwip_bind(__VA_ARGS__))\n", "")
    assert files[VFS_SOCKET] != tree[VFS_SOCKET]
    assert any("lwip_bind()" in p for p in section_problems(files))


def test_a_vfs_call_with_no_section_is_found(tree):
    files = dict(tree)
    files[VFS_FILES[0]] = tree[VFS_FILES[0]].replace("duneos_vfs_section_begin(", "duneos_vfs_nothing(")
    assert any("vfs_dispatch.h" in p for p in section_problems(files))


def test_a_raw_supervisor_lock_is_found(tree):
    files = dict(tree)
    files[SUPERVISOR] = tree[SUPERVISOR] + "\nstatic void x(void) { osal_mutex_lock(s_lock); }\n"
    assert any("svlock" in p for p in section_problems(files))


def test_a_delete_without_the_check_is_found(tree):
    text = tree[SUPERVISOR] + "\nstatic void kill_it(osal_task_t t)\n{\n    osal_task_delete(t);\n}\n"
    assert any("without being stopped first" in p for p in delete_problems(text))
    stopped = text.replace("osal_task_delete(t);", "osal_task_suspend(t);\n    osal_task_delete(t);")
    assert any("without the section check after the stop" in p for p in delete_problems(stopped))
    unresumed = ("\nstatic void kill_it(osal_task_t t, app_slot_t *s)\n{\n    osal_task_suspend(t);\n"
                 "    forced_exit_commit(s, 0);\n    osal_task_delete(t);\n}\n")
    assert any("does not resume" in p for p in delete_problems(tree[SUPERVISOR] + unresumed))


def test_a_delete_without_the_stop_is_found(tree):
    text = tree[SUPERVISOR].replace("        osal_task_suspend(msg.task);\n", "", 1)
    assert any("without being stopped first" in p for p in delete_problems(text))


LAUNCHING = ("duneos_run", "duneos_supervisor_launch", "duneos_supervisor_start_by_name",
             "duneos_child_spawn", "duneos_child_spawn_piped", "duneos_spawn",
             "api:supervisor_launch")
SPAWNING = ("duneos_child_spawn", "duneos_child_spawn_piped", "duneos_spawn")
TAKES_SV_LOCK = ("duneos_service_ready", "duneos_signal_register", "api:service_ready")


def test_an_export_that_loads_an_app_is_classed_by_the_section_around_the_load(tree):
    # the loader's lock is taken after the supervisor's lock is given back
    table, _ = parse_classes(tree[CLASSES])
    for name in LAUNCHING:
        cls, via = table[name]
        fn = "child_spawn_common" if name in SPAWNING else "launch_policy_keeping"
        assert cls == "section" and via == ["wrap", "supervisor.c:" + fn], name


def test_a_launch_without_a_section_around_the_load_is_found(tree):
    files = dict(tree)
    files[SUPERVISOR] = tree[SUPERVISOR].replace(
        "duneos_supervisor_io_enter(", "duneos_supervisor_io_nothing(")
    assert files[SUPERVISOR] != tree[SUPERVISOR]
    assert any("launch_policy_keeping" in p for p in section_problems(files))


def test_an_export_that_takes_the_supervisor_lock_is_not_classed_pure(tree):
    table, _ = parse_classes(tree[CLASSES])
    for name in TAKES_SV_LOCK:
        assert table[name][0] == "section", name


def test_a_section_end_is_a_safe_point_only_at_depth_zero(tree):
    text = _strip_c(tree[SUPERVISOR])
    body = function_body(tree[SUPERVISOR], "duneos_supervisor_io_leave")
    assert "if (!io_depth_add(-1, &watch)) return;" in body
    assert body.index("if (!io_depth_add(-1, &watch)) return;") < body.index("duneos_supervisor_stop_point()")
    assert "duneos_supervisor_stop_point" not in function_body(
        tree[SUPERVISOR], "duneos_supervisor_io_leave_nostop")
    assert "io_leave_nostop" in text


def _one_section_around(text, outer, inner):
    """`outer` is `io_enter(); ... inner(...); ... io_leave_nostop();` and `inner` opens or ends no section."""
    wrapper = _strip_c(function_body(text, outer) or "")
    body = _strip_c(function_body(text, inner) or "")
    shape = re.search(r"io_enter\(\);\s*int rc = %s\([^;]*\);\s*duneos_supervisor_io_leave_nostop\(\);"
                      % re.escape(inner), wrapper)
    return bool(shape) and "io_leave(" not in wrapper and "io_enter(" not in body \
        and "io_leave" not in body and "stop_point" not in body


def test_a_launch_is_one_section_that_ends_without_a_safe_point(tree):
    assert _one_section_around(tree[SUPERVISOR], "launch_policy_keeping", "launch_policy_keeping_impl")


def test_a_spawn_is_one_section_from_the_reservation_to_the_commit(tree):
    assert _one_section_around(tree[SUPERVISOR], "child_spawn_common", "child_spawn_impl")


def test_a_launch_that_ends_a_section_inside_is_found(tree):
    text = tree[SUPERVISOR].replace(
        "    int err = s_loader_ops.load(path, &app);\n",
        "    duneos_supervisor_io_enter();\n    int err = s_loader_ops.load(path, &app);\n"
        "    duneos_supervisor_io_leave();\n", 1)
    assert text != tree[SUPERVISOR]
    assert not _one_section_around(text, "launch_policy_keeping", "launch_policy_keeping_impl")


def test_a_spawn_with_a_safe_point_at_its_end_is_found(tree):
    text = tree[SUPERVISOR].replace(
        "int rc = child_spawn_impl(path, pid, upstream, pipe_out, job);\n    duneos_supervisor_io_leave_nostop();",
        "int rc = child_spawn_impl(path, pid, upstream, pipe_out, job);\n    duneos_supervisor_io_leave();", 1)
    assert text != tree[SUPERVISOR]
    assert not _one_section_around(text, "child_spawn_common", "child_spawn_impl")


def _guards(text):
    """Line number -> the preprocessor conditions open on that line."""
    stack, out = [], []
    for line in text.splitlines():
        d = re.match(r"\s*#\s*(ifdef|ifndef|if|else|elif|endif)\b(.*?)(/\*.*)?$", line)
        if d and d[1] in ("ifdef", "ifndef", "if"):
            stack.append((d[1], d[2].strip()))
        elif d and d[1] in ("else", "elif"):
            stack[-1] = (d[1], stack[-1])
        elif d:
            stack.pop()
        out.append(tuple(stack))
    return out


def _wrappers_outside_their_export_guard(text):
    """The `sec_*` wrappers whose definition and SYM row are not under the same conditions: such
    a wrapper is unused, or calls an undeclared function, on the boards without the driver."""
    lines, guards = text.splitlines(), _guards(text)
    defined = {m[1]: guards[i] for i, l in enumerate(lines)
               if (m := re.match(r"static .*\b(sec_\w+)\(", l))}
    rows = {m[1]: guards[i] for i, l in enumerate(lines)
            if (m := re.search(r"SYM(?:_P)?\(.*\b(sec_\w+)", l))}
    assert defined and rows
    return sorted(n for n, g in rows.items() if n in defined and defined[n] != g)


def test_a_wrapper_is_compiled_exactly_where_its_export_is():
    text = (REPO_ROOT / "kernel/duneos_kernel/src/symbols.c").read_text(encoding="utf-8")
    assert _wrappers_outside_their_export_guard(text) == []
    bare = text.replace("#ifdef CONFIG_DUNEOS_DRV_USB_CDC\nstatic void sec_usb_set_boot_mode",
                        "#if 1\nstatic void sec_usb_set_boot_mode")
    assert bare != text
    assert _wrappers_outside_their_export_guard(bare) == ["sec_usb_set_boot_mode"]


def test_a_dev_read_outside_a_section_is_found(tree):
    files = dict(tree)
    files[VFS_DEV] = tree[VFS_DEV].replace("bool sec = !f->drv->read_waits &&", "bool sec = f->drv->readable &&")
    assert files[VFS_DEV] != tree[VFS_DEV]
    assert any("devfs_read" in p for p in section_problems(files))


def test_a_driver_that_reads_outside_a_section_must_be_on_the_list(tree):
    path = SRC + "drivers/drv_uart.c"
    files = dict(tree)
    files[path] = tree[path].replace(".read  = uart_read_cb,", ".read  = uart_read_cb, .read_waits = true,", 1)
    assert files[path] != tree[path]
    assert any("drv_uart.c sets read_waits" in p for p in section_problems(files))


def test_the_shell_pipe_is_the_only_driver_outside_a_section(tree):
    assert _devfs_problems(tree) == []


def test_a_refused_post_of_the_timer_goes_through_the_policy(tree):
    body = _strip_c(function_body(tree[SUPERVISOR], "slot_watch") or "")
    assert "duneos_stop_state_posted(&st, false)" in body
    assert "duneos_wdt_posted(&s->crashed, false)" in body
    assert "s->stop_forced = false" not in body


def test_a_timer_that_keeps_its_own_copy_of_the_post_rule_is_found(tree):
    text = tree[SUPERVISOR].replace("duneos_stop_state_posted(&st, false);",
                                    "st.forced = false;", 1)
    assert text != tree[SUPERVISOR]
    assert "duneos_stop_state_posted(&st, false)" not in _strip_c(function_body(text, "slot_watch"))


def _ignored_stop_problems(sup: str) -> list[str]:
    problems = []
    if "slot_watch(s, now)" not in _strip_c(function_body(sup, "wdt_timer_cb")):
        problems.append("the timer does not use slot_watch")
    leave = _strip_c(function_body(sup, "duneos_supervisor_io_leave"))
    if "slot_watch(" not in leave:
        return problems + ["the section end does not check its slot"]
    gate, point = "if (!io_depth_add(-1, &watch)) return;", "duneos_supervisor_stop_point()"
    if gate not in leave or not leave.index(gate) < leave.index(point) < leave.index("slot_watch("):
        problems.append("the check is not after the outermost end and its safe point")
    if "s->task == self" not in leave:
        problems.append("the check is not limited to the slot's own task")
    for fn in ("duneos_supervisor_io_leave_nostop", "sv_unlock", "duneos_supervisor_io_enter"):
        body = _strip_c(function_body(sup, fn))
        if "slot_watch(" in body or "&watch" in body:
            problems.append(f"{fn} checks a slot")
    adder = _strip_c(function_body(sup, "io_depth_add"))
    for needle in ("duneos_stop_state_overdue(&st, now)", "duneos_supervisor_wdt_fires(",
                   "outer && delta < 0"):
        if needle not in adder:
            problems.append(f"io_depth_add lacks {needle}")
    return problems


def test_an_ignored_stop_is_ended_at_the_outermost_section_end_only(tree):
    assert _ignored_stop_problems(tree[SUPERVISOR]) == []


def test_a_section_end_that_checks_nothing_is_found(tree):
    text = tree[SUPERVISOR].replace("slot_watch(s, osal_uptime_ms());", "(void)s;", 1)
    assert text != tree[SUPERVISOR]
    assert _ignored_stop_problems(text)


def test_a_check_inside_a_section_end_without_a_safe_point_is_found(tree):
    text = tree[SUPERVISOR].replace("    (void)io_depth_add(-1, NULL);\n}",
                                    "    (void)io_depth_add(-1, NULL);\n    slot_watch(NULL, 0);\n}", 1)
    assert text != tree[SUPERVISOR]
    assert _ignored_stop_problems(text)
