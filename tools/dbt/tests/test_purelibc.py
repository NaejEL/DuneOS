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
