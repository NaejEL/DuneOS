"""A struct the kernel fills in memory an app owns is declared once, in a kernel header.

A private copy in `apps/` or `sdk/` keeps the layout it was written with: when the kernel
struct grows, the copy still sizes the app's array, and the kernel writes past its end
(`shell_slot_t` and `services.c` did exactly that with `duneos_slot_info_t`). Everything is
read from the git index (LEG-38); the planted copy of the red proof lives in `tmp_path`.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
KERNEL_HEADERS = "kernel/duneos_kernel/include/duneos/"
APP_ROOTS = ("apps/", "sdk/")
TYPEDEF_END = re.compile(r"^\}\s*(\w+)\s*;", re.M)
TYPEDEF_BLOCK = re.compile(r"typedef\s+struct\s*\w*\s*\{(.*?)\}\s*(\w+)\s*;", re.S)
SAME_TYPE = {"_Bool": "bool", "unsigned": "uint32_t", "unsigned int": "uint32_t",
             "duneos_restart_policy_t": "int"}
FILL_ENTRY =re.compile(r"\bduneos_supervisor_(?:list_\w+|pid_info)\b")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def kernel_struct_names(texts):
    return {m.group(1) for text in texts for m in TYPEDEF_END.finditer(text)}


def private_copies(kernel_texts, app_files):
    """(path, name) for each app or SDK file that closes a typedef the kernel headers declare."""
    names = kernel_struct_names(kernel_texts)
    return sorted((path, m.group(1)) for path, text in app_files.items()
                  for m in TYPEDEF_END.finditer(text) if m.group(1) in names)


FILL_PROTO = re.compile(
    r"\bduneos_supervisor_(?:list_\w+|pid_info)\s*\(\s*(?:int\s+\w+\s*,\s*)?(\w+)\s*\*")


def member_shape(body):
    """Member types of a struct body, comments and names dropped."""
    body = re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S)
    shape = []
    for decl in body.split(";"):
        decl = decl.strip()
        if not decl:
            continue
        m = re.match(r"(.*?)(\w+)\s*(\[[^\]]*\])?$", decl, re.S)
        if m:
            kind = " ".join(m.group(1).split()).replace(" *", "*")
            kind = SAME_TYPE.get(kind, kind)
            shape.append(kind + (m.group(3) or ""))
        else:
            shape.append(decl)
    return tuple(shape)


def renamed_copies(kernel_texts, app_files, min_members=3):
    """(path, name) for each app struct whose member types equal a kernel struct's."""
    rows = {m.group(1) for text in kernel_texts for m in FILL_PROTO.finditer(text)}
    shapes = {member_shape(m.group(1)) for text in kernel_texts
              for m in TYPEDEF_BLOCK.finditer(text) if m.group(2) in rows}
    shapes = {sh for sh in shapes if len(sh) >= min_members}
    return sorted((path, m.group(2)) for path, text in app_files.items()
                  for m in TYPEDEF_BLOCK.finditer(text)
                  if member_shape(m.group(1)) in shapes)


def untyped_fill_calls(app_files):
    """(path, entry point) where the buffer handed to a kernel fill function is typed `void`.

    A prototype with `void *out` or a `(void *)` cast hides which struct the buffer holds,
    so a private copy of it passes the compiler (the renamed `shell_slot_t` of the shell)."""
    found = []
    for path, text in app_files.items():
        for m in FILL_ENTRY.finditer(text):
            rest = text[m.end():]
            if not rest.lstrip().startswith("("):
                continue
            first = rest.split("(", 1)[1].split(",", 1)[0]
            if re.search(r"\bvoid\b", first):
                found.append((path, m.group(0)))
    return sorted(set(found))


def all_findings(kernel_texts, app_files):
    return (private_copies(kernel_texts, app_files) + renamed_copies(kernel_texts, app_files)
            + untyped_fill_calls(app_files))


def tracked(prefixes, suffixes):
    return [p for p in git("ls-files", "-z").split("\0")
            if p.startswith(prefixes) and p.endswith(suffixes)]


def test_no_app_or_sdk_file_redeclares_a_kernel_struct():
    kernel = [blob(p) for p in tracked((KERNEL_HEADERS,), (".h",))]
    apps = {p: blob(p) for p in tracked(APP_ROOTS, (".c", ".h"))}
    assert kernel and apps
    assert all_findings(kernel, apps) == []


PROTO = "int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count);\n"
KERNEL_ROW = ("typedef struct {\n    char name[64];\n    bool active;\n    int policy;\n"
              "    uint32_t n;\n} duneos_slot_info_t;\n")


def test_a_renamed_plant_is_found(tmp_path):
    header = tmp_path / "slot_info.h"
    header.write_text(KERNEL_ROW + PROTO)
    planted = tmp_path / "shell.c"
    planted.write_text("typedef struct {\n    char name[64];  /* x */\n    bool on;\n"
                       "    int p;\n    uint32_t restarts;\n} shell_slot_t;\n")
    found = renamed_copies([header.read_text()], {"apps/x/shell.c": planted.read_text()})
    assert found == [("apps/x/shell.c", "shell_slot_t")]


def test_an_untyped_fill_call_is_found(tmp_path):
    planted = tmp_path / "shell.c"
    planted.write_text("extern int duneos_supervisor_list_slots(void *out, int count);\n"
                       "int f(void) { return duneos_supervisor_list_slots((void *)s, 4); }\n"
                       "int g(void) { return duneos_supervisor_list_mem(rows, 4); }\n")
    found = untyped_fill_calls({"apps/x/shell.c": planted.read_text()})
    assert found == [("apps/x/shell.c", "duneos_supervisor_list_slots")]


def test_the_pre_change_shell_and_services_are_flagged():
    kernel = [blob(KERNEL_HEADERS + "slot_info.h"), PROTO]
    shell = ("extern int  duneos_supervisor_list_slots(void *out, int count);\n"
             "typedef struct {\n    char     name[64];   /* DUNEOS_APP_NAME_MAX */\n"
             "    _Bool    active;\n    int      restart_policy;\n    unsigned restart_count;\n"
             "} shell_slot_t;\n"
             "int n = duneos_supervisor_list_slots((void *)slots, BG_SLOTS);\n")
    services = ("typedef struct {\n    char name[DUNEOS_APP_NAME_MAX];\n    bool active;\n"
                "    duneos_restart_policy_t restart_policy;\n    unsigned int restart_count;\n"
                "} duneos_slot_info_t;\n")
    old = {"apps/system/shell_core/shell_cmds.c": shell,
           "apps/system/bin/services/services.c": services}
    assert renamed_copies(kernel, {"s.c": shell}) == [("s.c", "shell_slot_t")]
    assert untyped_fill_calls({"s.c": shell}) == [("s.c", "duneos_supervisor_list_slots")]
    found = all_findings(kernel, old)
    assert any(p.endswith("shell_cmds.c") for p, _ in found)
    assert any(p.endswith("services.c") for p, _ in found)


def test_a_planted_private_copy_is_found(tmp_path):
    header = tmp_path / "supervisor.h"
    header.write_text("typedef struct {\n    int a;\n} duneos_slot_info_t;\n")
    planted = tmp_path / "services.c"
    planted.write_text("typedef struct {\n    int a;\n} duneos_slot_info_t;\n"
                       "typedef struct {\n    int b;\n} mine_t;\n")
    found = private_copies([header.read_text()], {"apps/x/services.c": planted.read_text()})
    assert found == [("apps/x/services.c", "duneos_slot_info_t")]


def test_the_slot_row_has_one_header_copy_and_no_pid():
    text = blob(KERNEL_HEADERS + "slot_info.h")
    body = text[text.index("typedef struct {\n    char"):]
    body = body[:body.index("} duneos_slot_info_t;")]
    assert "pid" not in body
    assert "sizeof(duneos_slot_info_t) == 76" in text
    for path in ("supervisor.h", "libdune.h"):
        header = blob(KERNEL_HEADERS + path)
        assert "duneos/slot_info.h" in header, path
        assert "} duneos_slot_info_t;" not in header, path
