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
# the libgcc helpers the closure of the double parsers and `difftime` ask for.
APP_DEFINES = {"__errno", "__ashldi3", "__lshrdi3", "__floatdidf"}
NEW_NAMES = ("strtod", "strtof", "atof", "strtoimax", "strtoumax", "strerror_r",
             "__xpg_strerror_r", "time", "gmtime", "gmtime_r", "difftime")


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


def test_the_kernels_build_has_a_key_and_options_of_its_own():
    app = applibc.cache_key("1.8.10", "gcc 15", ["-mlongcalls"])
    assert applibc.cache_key("1.8.10", "gcc 15", ["-mlongcalls"], kernel=True) != app
    assert applibc.KERNEL_CMAKE_OPTIONS == {"__IO_LONG_LONG": "ON", "__IO_POS_ARGS": "ON"}
    for line in ("#define __STDIO_LOCKING", "#define __FAST_BUFIO", "#define BUFSIZ 128",
                 "#undef __INIT_FINI_FUNCS",
                 "#define _XTENSA_HAVE_CONFIG_CORE_ISA_H"):
        assert line in applibc.KERNEL_CONFIG_LINES.splitlines()


def test_the_component_of_the_kernels_libc_names_what_the_build_command_prints():
    cmake = git_show("platform/esp_idf/esp_libc/project_include.cmake")
    assert "-m dbt.applibc ${CMAKE_C_COMPILER}" in cmake
    for name in ("DUNEOS_LIBC_ARCHIVE", "DUNEOS_LIBC_INCLUDE", "DUNEOS_PICOLIBC_SOURCES"):
        assert re.search(rf"list\(GET _out \d {name}\)", cmake), name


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


def test_policy_holds_the_default_new_names():
    assert set(NEW_NAMES) <= policy()["libc"]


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


P4_FLAGS = ["-mno-relax", "-msmall-data-limit=0", "-mabi=ilp32f",
            "-march=rv32imafc_zicsr_zifencei"]
C3_FLAGS = ["-mno-relax", "-msmall-data-limit=0", "-mabi=ilp32",
            "-march=rv32imc_zicsr_zifencei"]


def test_the_app_libc_of_a_hard_float_cpu_is_built_for_that_abi():
    assert "-mabi=ilp32f" in applibc.machine_flags(P4_FLAGS + ["-Os", "-isystem/x"])
    assert "-mabi=ilp32" in applibc.machine_flags(C3_FLAGS)


def test_the_cache_key_differs_between_the_float_abis():
    p4 = applibc.cache_key("1.8.10", "gcc 15", P4_FLAGS)
    c3 = applibc.cache_key("1.8.10", "gcc 15", C3_FLAGS)
    assert p4 != c3
    assert p4 != applibc.cache_key("1.8.10", "gcc 15",
                                   [f.replace("ilp32f", "ilp32") for f in P4_FLAGS])


def test_only_a_single_precision_cpu_takes_the_float_only_math_code():
    assert applibc.float_only_math(P4_FLAGS)
    assert not applibc.float_only_math(C3_FLAGS)
    assert not applibc.float_only_math(["-mlongcalls"])


def test_xtensa_cache_keys_do_not_move():
    flags = ["-mlongcalls"]
    plain = applibc.cache_key("1.8.10", "gcc 15", flags)
    assert plain == applibc.cache_key("1.8.10", "gcc 15", flags)
    assert applibc.FLOAT_ONLY_MATH_KEY not in "\n".join(
        [*sorted(flags), *(f"{k}={v}" for k, v in sorted(applibc.CMAKE_OPTIONS.items()))])


def fake_build(tmp_path, header_line, flags_line):
    include = tmp_path / "b" / applibc.INCLUDE_SUBDIR
    include.mkdir(parents=True)
    (include / applibc.CONFIG_HEADER).write_text(f"{header_line}\n#define __OBSOLETE_MATH_DOUBLE ON\n")
    (tmp_path / "b" / "build.ninja").write_text(f"  FLAGS = -Os {flags_line} -fno-builtin\n")
    return tmp_path / "b"


def test_the_float_only_selection_rewrites_the_header_and_drops_rounding_math(tmp_path):
    build = fake_build(tmp_path, "#define __OBSOLETE_MATH_FLOAT ON",
                       "-Wold-style-definition -frounding-math -fsignaling-nans")
    applibc.select_float_only_math(build)
    header = (build / applibc.INCLUDE_SUBDIR / applibc.CONFIG_HEADER).read_text()
    assert "#define __OBSOLETE_MATH_FLOAT 1\n" in header
    assert "#define __OBSOLETE_MATH_DOUBLE ON" in header
    assert "frounding-math" not in (build / "build.ninja").read_text()
    assert "-fsignaling-nans -fno-builtin" in (build / "build.ninja").read_text()


def test_the_float_only_selection_fails_loudly_when_picolibc_changes(tmp_path):
    with pytest.raises(applibc.AppLibcError, match="__OBSOLETE_MATH_FLOAT"):
        applibc.select_float_only_math(
            fake_build(tmp_path / "a", "#define __OBSOLETE_MATH_FLOAT 1", "-frounding-math"))
    with pytest.raises(applibc.AppLibcError, match="frounding-math"):
        applibc.select_float_only_math(
            fake_build(tmp_path / "b", "#define __OBSOLETE_MATH_FLOAT ON", "-fno-builtin"))


SOFT_DOUBLE = re.compile(r"^__(?:mul|add|sub|div|extend|trunc|float|fix|eq|ne|lt|le|gt|ge)"
                         r"\w*[sd][fi]\w*$")
FLOAT_MATH = ("sinf", "cosf", "tanf", "sqrtf", "expf", "logf", "log10f", "powf", "atan2f",
              "atanf", "asinf", "acosf", "floorf", "ceilf", "fmodf", "hypotf", "fabsf", "fmaf",
              "strtof")


def test_the_p4_app_libc_float_math_needs_no_software_double(tmp_path, monkeypatch):
    """Built for real: sinf and its siblings reference no libgcc double helper (Q8)."""
    from dbt.toolchain import esp_idf
    cfg = {"board": {"arch": "riscv32", "cpu": "esp32p4", "name": "fixture"}}
    try:
        tc = esp_idf.find_compiler("riscv32", "esp32p4")
    except SystemExit:
        pytest.skip("riscv32-esp-elf-gcc not found")
    if not (applibc.PICOLIBC_DIR / "CMakeLists.txt").is_file():
        pytest.skip("the PicoLibc submodule is not checked out")
    monkeypatch.setattr(applibc, "CACHE_DIR", tmp_path)
    flags = esp_idf.cflags(cfg)
    archive = applibc.ensure(tc, flags).archive
    index = purelibc.index_archive(tc, archive)
    for name in FLOAT_MATH:
        member = index.defs[name]
        assert not {r for r in index.refs[member] if SOFT_DOUBLE.match(r)}, \
            f"{name} ({member}) calls software double arithmetic"
