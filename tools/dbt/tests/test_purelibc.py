"""POSIX-02 - pure libc comes from the toolchain archive, kernel state stays
exported. The archives are synthetic (nm / readelf text and ELF bytes built
here), the export list and the policy are read from the git index: no
toolchain, no build directory (LEG-38)."""

import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt import purelibc, symcheck  # noqa: E402
from test_symcheck import STB_GLOBAL, STB_WEAK, make_rel  # noqa: E402

NM = """\
libc_string_strpbrk.c.o:
00000000 T strpbrk

libc_search_qsort.c.o:
00000000 T qsort
         U memcpy
         U swapfunc

libc_search_swap.c.o:
00000000 T swapfunc

libc_stdio_fopen.c.o:
00000000 T fopen
         U _open
         U malloc

libc_stdlib_strtod.c.o:
00000000 T strtod
         U errno
         w __weak_hook

libc_errno.c.o:
00000000 B errno

libc_stdlib_abs.c.o:
00000000 W abs

libc_string_strlen.c.o:
00000000 T strlen
"""

READELF = """\
File: /x/libc.a(libc_errno.c.o)
There are 5 section headers, starting at offset 0x1:

Section Headers:
  [Nr] Name              Type            Addr     Off    Size   ES Flg Lk Inf Al
  [ 1] .tbss             NOBITS          00000000 000034 000004 00 WAT  0   0  4

File: /x/libc.a(libc_string_strpbrk.c.o)
Section Headers:
  [ 1] .text.strpbrk     PROGBITS        00000000 000034 000024 00  AX  0   0  4
"""

GCC_NM = """\
_ashldi3.o:
00000000 T __ashldi3
"""


def archive(nm=NM, readelf=READELF, path="/x/libc.a"):
    defs, refs = purelibc.parse_nm(nm)
    return purelibc.Archive(path, defs, refs,
                            purelibc.parse_tls_members(readelf))


def policy(*libc):
    return {"libc": frozenset(libc or ("strpbrk", "qsort", "fopen", "strtod",
                                       "abs", "strlen")),
            "libgcc": re.compile(r"^__ashldi3$")}


def git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def exported():
    return symcheck.exported_names(git_show(symcheck.SYMBOLS_C))


def test_parse_nm_reads_definitions_and_needs():
    defs, refs = purelibc.parse_nm(NM)
    assert defs["strpbrk"] == "libc_string_strpbrk.c.o"
    assert defs["abs"] == "libc_stdlib_abs.c.o"
    assert refs["libc_search_qsort.c.o"] == {"memcpy", "swapfunc"}
    assert "__weak_hook" not in refs["libc_stdlib_strtod.c.o"]


def test_parse_tls_members_names_the_members_with_a_tls_section():
    assert purelibc.parse_tls_members(READELF) == {"libc_errno.c.o"}


def test_a_pure_function_the_table_lacks_is_linked_in_not_imported():
    assert "strpbrk" not in exported()
    chosen = purelibc.select_members(
        ["strpbrk"], set(), exported(), policy(), archive(), None)
    assert set(chosen) == {"libc_string_strpbrk.c.o"}


def test_helpers_and_cross_archive_names_follow_the_root():
    libgcc = archive(GCC_NM, "", "/x/libgcc.a")
    chosen = purelibc.select_members(
        ["qsort", "__ashldi3"], set(), {"memcpy"}, policy(), archive(), libgcc)
    assert set(chosen) == {"libc_search_qsort.c.o", "libc_search_swap.c.o",
                           "_ashldi3.o"}


def test_a_name_the_table_exports_is_never_linked_in():
    assert "strlen" in exported()
    chosen = purelibc.select_members(
        ["strlen"], set(), exported(), policy(), archive(), None)
    assert chosen == {}


def test_a_name_the_app_defines_is_not_pulled_again():
    chosen = purelibc.select_members(
        ["abs"], {"abs"}, set(), policy(), archive(), None)
    assert chosen == {}


def test_a_kernel_state_function_is_never_linked_in_and_stays_a_gap():
    ex = exported()
    elf = make_rel([("strpbrk", STB_GLOBAL, False),
                    ("fopen", STB_GLOBAL, False),
                    ("socket", STB_GLOBAL, False),
                    ("app_main", STB_GLOBAL, True)])
    undefined = symcheck.undefined_symbols(elf)
    assert symcheck.missing_exports(elf, ex) == ["fopen", "strpbrk"]

    chosen = purelibc.select_members(
        undefined, symcheck.defined_symbols(elf), ex,
        policy("strpbrk"), archive(), None)
    assert set(chosen) == {"libc_string_strpbrk.c.o"}

    provided = {n for m, a in chosen.items()
                for n, owner in a.defs.items() if owner == m}
    still_missing = [n for n in symcheck.missing_exports(elf, ex)
                     if n not in provided]
    assert still_missing == ["fopen"]
    assert "socket" in ex


def test_a_function_that_needs_tls_errno_is_not_linked_in():
    chosen = purelibc.select_members(
        ["strtod"], set(), set(), policy(), archive(), None)
    assert chosen == {}


def test_a_closure_that_fails_pulls_nothing_of_its_own():
    chosen = purelibc.select_members(
        ["fopen"], set(), set(), policy(), archive(), None)
    assert chosen == {}


def test_defined_symbols_reads_what_the_app_provides():
    elf = make_rel([("app_main", STB_GLOBAL, True),
                    ("strpbrk", STB_GLOBAL, False),
                    ("hook", STB_WEAK, False)])
    assert symcheck.defined_symbols(elf) == {"app_main"}
    assert symcheck.undefined_symbols(elf) == ["strpbrk"]


def test_the_policy_names_no_exported_symbol_and_no_libdune_function():
    names = yaml.safe_load(git_show("tools/dbt/libc_pure.yaml"))["libc"]
    assert len(names) == len(set(names))
    assert not set(names) & exported()
    libdune = "".join(git_show(f"libdune/src/{p.name}")
                      for p in (REPO_ROOT / "libdune" / "src").glob("*.c"))
    for name in names:
        assert not re.search(rf"^\S[^;\n]*\b{name}\(", libdune, re.MULTILINE), \
            f"libdune defines {name}: it must not also be pulled from libc"


@pytest.mark.parametrize("name", [
    "malloc", "free", "open", "read", "write", "fopen", "printf", "exit",
    "abort", "getenv", "socket", "errno", "strtol"])
def test_the_policy_never_allows_what_touches_kernel_state(name):
    # `time` left this list with POSIX-03: its member reads the clock through
    # the exported gettimeofday and holds no state of its own.
    assert name not in yaml.safe_load(
        git_show("tools/dbt/libc_pure.yaml"))["libc"]


TZ_NM = """\
libc_time_lcltime_r.c.o:
00000000 T localtime_r
         U tzset
         U __retarget_lock_acquire_recursive

libc_time_tzset.c.o:
00000000 T tzset
         U getenv
         U __lock___libc_recursive_mutex

libc_stdlib_getenv.c.o:
00000000 T getenv
         U __retarget_lock_acquire_recursive
"""

DUNE_NM = """\
libdune_env.c.o:
00000000 T getenv
         U __retarget_lock_acquire_recursive
         U malloc

libdune_lock.c.o:
00000000 T __retarget_lock_acquire_recursive
00000000 D __lock___libc_recursive_mutex
         U pthread_mutex_lock
"""


def test_a_libc_member_that_needs_getenv_and_the_locks_takes_libdunes():
    libdune = archive(DUNE_NM, "", "/x/libdune.a")
    ex = {"malloc", "pthread_mutex_lock"}
    chosen = purelibc.select_members(
        ["localtime_r"], set(), ex, policy("localtime_r"),
        archive(TZ_NM, ""), None, libdune)
    assert set(chosen) == {"libc_time_lcltime_r.c.o", "libc_time_tzset.c.o",
                           "libdune_env.c.o", "libdune_lock.c.o"}
    assert chosen["libdune_env.c.o"] is libdune
    assert chosen["libc_time_tzset.c.o"] is not libdune


def test_without_libdune_the_same_closure_is_refused():
    # The old pass-2 link: nothing defines the locks, so the member's closure
    # cannot be satisfied and localtime_r stayed undefined.
    chosen = purelibc.select_members(
        ["localtime_r"], set(), set(), policy("localtime_r"),
        archive(TZ_NM, ""), None)
    assert chosen == {}


def test_libdune_members_are_extracted_into_their_own_directory(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(purelibc.subprocess, "run",
                        lambda cmd, **kw: calls.append((cmd, kw["cwd"])))
    libdune = archive(DUNE_NM, "", "/x/libdune.a")
    objs = purelibc.extract({"ar": "ar"}, {"libdune_env.c.o": libdune}, tmp_path)
    assert objs == [tmp_path / "libdune" / "libdune_env.c.o"]
    assert calls[0][1] == tmp_path / "libdune"


PARTIAL_DUNE_NM = """\
libdune_env.o:
00000000 D environ
00000000 T getenv
00000000 T setenv
"""

PARTIAL_TZ_NM = """\
tzset.c.obj:
00000000 T tzset
         U getenv
"""


def test_a_member_the_first_link_holds_in_part_is_kept_not_linked_twice():
    """libdune_env.o is in pass 1 for setenv, with getenv collected: taking
    the object again would define setenv and environ a second time."""
    dune = archive(PARTIAL_DUNE_NM, "", "/x/libdune.a")
    libc = archive(PARTIAL_TZ_NM, "", "/x/libc.a")
    conflicts = set()
    chosen = purelibc.select_members(
        ["tzset"], {"setenv", "environ"}, set(), policy("tzset"), libc, None,
        dune, conflicts)
    assert chosen == {}
    assert conflicts == {"getenv"}


def test_the_same_member_is_taken_when_the_first_link_has_none_of_it():
    dune = archive(PARTIAL_DUNE_NM, "", "/x/libdune.a")
    libc = archive(PARTIAL_TZ_NM, "", "/x/libc.a")
    conflicts = set()
    chosen = purelibc.select_members(
        ["tzset"], set(), set(), policy("tzset"), libc, None, dune, conflicts)
    assert set(chosen) == {"tzset.c.obj", "libdune_env.o"}
    assert conflicts == set()


MATH_NM = """\
sf_sin.c.obj:
00000000 T sinf
         U __kernel_sinf
         U __rem_pio2f
         U __math_invalidf

kf_sin.c.obj:
00000000 T __kernel_sinf

sf_rem_pio2.c.obj:
00000000 T __rem_pio2f

math_errf_invalidf.c.obj:
00000000 T __math_invalidf
         U __errno
"""


def test_a_math_function_is_linked_from_the_libc_and_the_kernel_exports_none_of_them():
    pol = {"libc": frozenset(yaml.safe_load(git_show("tools/dbt/libc_pure.yaml"))["libc"]),
           "libgcc": re.compile(".^")}
    assert {"sinf", "sqrtf", "powf", "atan2f", "floorf", "fmaf", "sin", "pow"} <= pol["libc"]
    defs, refs = purelibc.parse_nm(MATH_NM)
    archive = purelibc.Archive("/x/libc.a", defs, refs, set())
    chosen = purelibc.select_members({"sinf"}, {"__errno"}, exported(), pol, archive, None)
    assert set(chosen) == {"sf_sin.c.obj", "kf_sin.c.obj", "sf_rem_pio2.c.obj",
                           "math_errf_invalidf.c.obj"}


def test_the_math_names_of_the_policy_are_declared_by_math_h_and_none_is_long_double():
    import json
    probe = json.loads(git_show("tools/dbt/posix_probe.json"))["interfaces"]
    names = set(yaml.safe_load(git_show("tools/dbt/libc_pure.yaml"))["libc"])
    math = {n for n, v in probe.items() if v.get("declared_by") == "math.h"}
    for n in names & math:
        assert not (n.endswith("l") and n[:-1] in math), f"{n} is long double"
    assert {"sin", "sinf", "cosf", "expf", "logf", "atan2f", "floorf"} <= names & math


def test_the_libgcc_selected_for_the_flags_matches_their_float_abi(monkeypatch):
    from dbt import applibc
    from dbt.toolchain import esp_idf
    try:
        tc = esp_idf.find_compiler("riscv32", "esp32p4")
    except SystemExit:
        pytest.skip("riscv32-esp-elf-gcc not found")
    monkeypatch.setattr(applibc, "ensure", lambda tc, flags: applibc.Built(Path("/x/libc.a"), Path("/x")))

    def libgcc(cpu):
        cfg = {"board": {"arch": "riscv32", "cpu": cpu, "name": "fixture"}}
        return purelibc.archives_for(tc, esp_idf.cflags(cfg))[1].as_posix()

    assert libgcc("esp32p4").endswith("/ilp32f/libgcc.a")
    assert libgcc("esp32c3").endswith("/ilp32/libgcc.a")
