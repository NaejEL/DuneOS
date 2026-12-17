"""OSAL-03 - the app libc is a pinned, TLS-free PicoLibc built by dbt.

Nothing here compiles or reads a build directory (LEG-38). The archive's index
is a recorded slice of the real one (`applibc_nm.txt`, `applibc_readelf.txt`:
the members every name the policy allows can pull in); the policy, the export
list, the submodule pin and the layout record are read from the git index.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import applibc, purelibc, symcheck  # noqa: E402

HERE = Path(__file__).parent
FORBIDDEN_STATE = {"malloc", "free", "realloc", "calloc", "stdin", "stdout",
                   "stderr", "__iob"}
# What the app itself defines when libdune is linked: errno's function, and
# the libgcc helpers the closure of the double parsers asks for.
APP_DEFINES = {"__errno", "__ashldi3", "__lshrdi3"}
NEW_NAMES = ("strtod", "strtof", "atof", "strtoimax", "strtoumax", "strerror_r",
             "__xpg_strerror_r")


def git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def recorded_archive():
    defs, refs = purelibc.parse_nm((HERE / "applibc_nm.txt").read_text())
    tls = purelibc.parse_tls_members((HERE / "applibc_readelf.txt").read_text())
    return purelibc.Archive("/x/libc.a", defs, refs, tls), (HERE / "applibc_nm.txt").read_text()


def policy():
    data = yaml.safe_load(git_show("tools/dbt/libc_pure.yaml"))
    return {"libc": frozenset(data["libc"]),
            "libgcc": re.compile(data["libgcc_pattern"])}


def exported():
    return symcheck.exported_names(git_show(symcheck.SYMBOLS_C))


def test_machine_flags_keeps_only_the_isa_flags():
    flags = ["-isystem/x", "-Os", "-mlongcalls", "-std=c17", "-mabi=ilp32"]
    assert applibc.machine_flags(flags) == ["-mlongcalls", "-mabi=ilp32"]


def test_cache_key_covers_version_compiler_and_flags():
    base = applibc.cache_key("1.8.10", "gcc 15", ["-mlongcalls"])
    assert base == applibc.cache_key("1.8.10", "gcc 15", ["-mlongcalls"])
    assert base != applibc.cache_key("1.8.11", "gcc 15", ["-mlongcalls"])
    assert base != applibc.cache_key("1.8.10", "gcc 16", ["-mlongcalls"])
    assert base != applibc.cache_key("1.8.10", "gcc 15", ["-mabi=ilp32"])


def test_toolchain_file_names_compiler_archiver_and_machine_flags():
    xt = applibc.toolchain_file(
        {"cc": Path("/t/xtensa-esp32s3-elf-gcc"), "ar": Path("/t/ar")},
        ["-mlongcalls"])
    assert "CMAKE_SYSTEM_PROCESSOR xtensa" in xt
    assert "set(TARGET_COMPILE_OPTIONS -mlongcalls)" in xt
    rv = applibc.toolchain_file(
        {"cc": Path("/t/riscv32-esp-elf-gcc"), "ar": Path("/t/ar")},
        ["-mabi=ilp32"])
    assert "CMAKE_SYSTEM_PROCESSOR riscv" in rv


def test_build_options_remove_tls_and_route_errno_through_the_function():
    assert applibc.CMAKE_OPTIONS["__THREAD_LOCAL_STORAGE"] == "OFF"
    assert applibc.CMAKE_OPTIONS["__PICOLIBC_ERRNO_FUNCTION"] == "__errno"


def test_missing_submodule_fails_loudly(tmp_path):
    with pytest.raises(applibc.AppLibcError, match="submodule update --init"):
        applibc.pinned_version(tmp_path)


def test_errno_through_function_accepts_a_reference_only():
    ok = "         U __errno\n00000000 T strtod\n"
    assert applibc.errno_through_function(ok)
    assert not applibc.errno_through_function("00000000 T strtod\n")
    assert not applibc.errno_through_function(ok + "00000004 B errno\n")
    assert not applibc.errno_through_function(ok + "         U errno\n")


def test_recorded_archive_has_no_tls_member_and_no_errno_object():
    archive, nm = recorded_archive()
    assert archive.tls == set()
    assert "errno" not in archive.defs
    assert applibc.errno_through_function(nm)


def test_a_tls_member_is_reported():
    text = ("File: /x/libc.a(errno.c.o)\nSection Headers:\n"
            "  [ 7] .tbss             NOBITS\n")
    assert applibc.tls_members(text) == {"errno.c.o"}


@pytest.mark.parametrize("name", NEW_NAMES)
def test_new_policy_name_selects_a_member_closure(name):
    assert name in policy()["libc"]
    archive, _ = recorded_archive()
    chosen = purelibc.select_members({name}, APP_DEFINES, exported(), policy(),
                                     archive, None)
    assert chosen, f"{name} has no closure in the app libc"
    assert archive.defs[name] in chosen


def test_policy_gains_exactly_the_default_new_names():
    old = set(yaml.safe_load(subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", "origin/main:tools/dbt/libc_pure.yaml"],
        capture_output=True, check=True).stdout.decode())["libc"])
    assert policy()["libc"] - old == set(NEW_NAMES)


def test_no_allocator_or_stdio_state_reaches_an_app():
    archive, _ = recorded_archive()
    pol = policy()
    chosen = purelibc.select_members(set(pol["libc"]), APP_DEFINES, exported(),
                                     pol, archive, None)
    assert {archive.defs[n] for n in NEW_NAMES} <= set(chosen)
    for member in chosen:
        defined = {n for n, m in archive.defs.items() if m == member}
        assert not defined & FORBIDDEN_STATE, member
        assert not archive.refs[member] & FORBIDDEN_STATE, member


def test_overlay_lays_sdk_files_over_upstream_but_never_the_config(tmp_path):
    sdk, built, dest = tmp_path / "sdk", tmp_path / "built", tmp_path / "dest"
    for root, files in ((sdk, {"picolibc.h": "sdk", "pthread.h": "t",
                               "sys/types.h": "sdk", "same.h": "x"}),
                        (built, {"picolibc.h": "upstream", "sys/types.h": "up",
                                 "same.h": "x", "arpa/inet.h": "a"})):
        for rel, body in files.items():
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_text(body)
    laid = applibc.overlay_headers(sdk, built, dest)
    assert laid == ["pthread.h", "sys/types.h"]
    assert (dest / "picolibc.h").read_text() == "upstream"
    assert (dest / "sys/types.h").read_text() == "sdk"
    assert (dest / "arpa/inet.h").read_text() == "a"


def test_submodule_pin_is_declared_and_matches_the_layout_record():
    modules = git_show(".gitmodules")
    assert 'path = third_party/picolibc' in modules
    record = json.loads(git_show("tools/dbt/libc_layout.json"))
    staged = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s",
                             "third_party/picolibc"], capture_output=True,
                            text=True, check=True).stdout.split()
    assert staged[0] == "160000"
    assert staged[1] == record["commit"]
    assert applibc.pinned_version() == record["picolibc"]
