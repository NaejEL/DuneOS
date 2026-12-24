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
VFS_FILES = (INC + "vfs_dispatch.h", SRC + "vfs/vfs_dispatch.c", SRC + "vfs/vfs_fdtable.c")

WATCHED = {CLASSES, SYMBOLS, API_H, SUPERVISOR, VFS_SOCKET, *VFS_FILES,
           SRC + "api.c", SRC + "drivers/net/drv_wifi.c"}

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
    paths.update(line for line in _git("ls-files", SRC + "drivers/net").splitlines()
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
        if "duneos_stop_state_commit(" not in before and "duneos_thread_reg_next_victim(" not in before:
            line = text.count("\n", 0, m.start()) + 1
            bad.append(f"supervisor.c: a task is deleted without the section check (line {line})")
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
    assert any("without the section check" in p for p in delete_problems(text))


LAUNCHING = ("duneos_run", "duneos_supervisor_launch", "duneos_supervisor_start_by_name",
             "duneos_child_spawn", "duneos_child_spawn_piped", "duneos_spawn",
             "api:supervisor_launch")
TAKES_SV_LOCK = ("duneos_service_ready", "duneos_signal_register", "api:service_ready")


def test_an_export_that_loads_an_app_is_classed_by_the_section_around_the_load(tree):
    # the loader's lock is taken after the supervisor's lock is given back
    table, _ = parse_classes(tree[CLASSES])
    for name in LAUNCHING:
        cls, via = table[name]
        assert cls == "section" and via == ["wrap", "supervisor.c:launch_policy_keeping"], name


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
    assert "if (io_depth_add(-1)) duneos_supervisor_stop_point();" in body
    assert "duneos_supervisor_stop_point" not in function_body(
        tree[SUPERVISOR], "duneos_supervisor_io_leave_nostop")
    assert "io_leave_nostop" in text


def test_a_loader_load_in_the_launch_ends_its_section_without_a_safe_point(tree):
    text = _strip_c(tree[SUPERVISOR])
    assert re.search(r"io_enter\(\);\s*int err = s_loader_ops\.load\(path, &app\);\s*"
                     r"duneos_supervisor_io_leave_nostop\(\);", text)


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
