"""POSIX-01 - the PSE52 + sockets + spawn conformance inventory is generated and cannot drift.

Every repository input is read from the git index (LEG-38); the probe record
is a tracked file, so nothing here needs the Xtensa compiler except the one
re-probe test, which skips by name when the compiler is absent.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, posix_inventory as P  # noqa: E402


def blob(path):
    return subprocess.run(
        ["git", "-C", str(REPO_ROOT), "show", f":{path}"],
        capture_output=True, check=True).stdout.decode()


def indexed_libdune():
    names = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "libdune/src"],
        capture_output=True, check=True, text=True).stdout.split()
    return {n: blob(n) for n in names if n.endswith(".c")}


def indexed_suite():
    names = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "apps/user/posix_suite"],
        capture_output=True, check=True, text=True).stdout.split()
    return {n: blob(n) for n in names if n.endswith((".c", ".h", ".yaml"))}


def inputs():
    return (blob("kernel/duneos_kernel/src/symbols.c"), indexed_libdune(),
            blob(P.CATALOG), blob(P.PROBE), blob(P.LIBC_POLICY),
            indexed_suite(), blob("tools/dbt/posix_results.json"))


def table(page):
    rows = {}
    for line in page.splitlines():
        if line.startswith("| `"):
            cells = [c.strip() for c in re.split(r"(?<!\\) \| ", line.strip("| "))]
            rows[cells[0].strip("`")] = cells
    return rows


def committed_rows():
    return table(blob(P.PAGE))


def cli_exit(argv):
    try:
        cli.main(argv)
    except SystemExit as exc:
        return exc.code
    return 0


CATALOG_TEXT = """\
groups:
  - unit: U_TEST
    level: PSE51
    headers:
      unistd.h: [pipe]
"""


def one(symbols="", libdune=None, probe=None, catalog=CATALOG_TEXT, libc=""):
    probe = probe if probe is not None else {
        "compiles": True, "declared_by": "unistd.h", "undefined": ["pipe"]}
    record = {"toolchain": "test", "interfaces": {"pipe": probe}}
    rows = P.classify(P.load_catalog(catalog), symbols, libdune or {}, record,
                      libc)
    return rows[0]


def test_catalog_is_complete_and_well_formed():
    entries = P.load_catalog(blob(P.CATALOG))
    names = [e.name for e in entries]
    assert len(names) == len(set(names))
    assert all(e.header and e.unit and e.level in P.LEVELS for e in entries)
    level = {e.name: e.level for e in entries}
    want = {
        "PSE51": ("pthread_create", "pthread_cond_wait", "sem_post",
                  "clock_gettime", "poll", "select"),
        "PSE52": ("opendir", "mkdir"),
        "EXT-SOCKETS": ("socket", "bind", "connect", "listen", "accept",
                        "send", "recv", "getsockopt", "setsockopt", "shutdown",
                        "getaddrinfo", "freeaddrinfo", "inet_pton"),
        "EXT-SPAWN": ("posix_spawn", "waitpid", "getpid"),
        "EXT-TERMIOS": ("tcgetattr", "tcsetattr", "cfsetspeed", "cfmakeraw",
                        "tcflush", "tcdrain"),
    }
    for lvl, names in want.items():
        for name in names:
            assert level[name] == lvl, name
    for name in ("fork", "execve", "pipe"):
        assert name not in level


def test_no_pse53_catalog_is_tracked():
    tracked = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "ls-files", "tools/dbt"],
        capture_output=True, check=True, text=True).stdout
    assert "pse53" not in tracked


def test_catalog_names_its_normative_source():
    head = "\n".join(l for l in blob(P.CATALOG).splitlines()
                     if l.startswith("#"))
    assert "1003.1-2017" in head and "1003.13" in head and "Zephyr" in head


def test_catalog_rejects_a_duplicate_name():
    text = CATALOG_TEXT.replace("[pipe]", "[pipe, pipe]")
    with pytest.raises(P.CatalogError):
        P.load_catalog(text)


def test_generator_is_deterministic():
    assert P.generate(*inputs()) == P.generate(*inputs())


def test_generator_defines_no_symbol_row_regex():
    source = blob("tools/dbt/posix_inventory.py")
    assert not re.search(r"SYM(?:_P)?\(", source)
    assert "from . import symcheck" in source


def test_a_name_linked_from_libc_is_provided_without_an_export():
    libc = "libc: [pipe]\nlibgcc_pattern: '^__ashldi3$'\n"
    assert one("").status == P.ABSENT
    row = one("", libc=libc)
    assert (row.status, row.source) == (P.PROVIDED, "libc")
    helper = {"compiles": True, "declared_by": "unistd.h",
              "undefined": ["pipe", "__ashldi3"]}
    assert one("", probe=helper, libc=libc).status == P.PROVIDED
    other = {"compiles": True, "declared_by": "unistd.h",
             "undefined": ["pipe", "fopen"]}
    row = one("", probe=other, libc=libc)
    assert row.status == P.ABSENT and "fopen" in row.missing


def test_an_export_row_flips_an_interface_to_resolvable():
    before = one("")
    after = one('    SYM("pipe", x),\n')
    assert before.status == P.ABSENT
    assert after.status == P.PROVIDED and after.source == "kernel"


def test_a_permissioned_export_shows_its_permission():
    row = one('    SYM_P("pipe", x, DUNEOS_PERM_NET),\n')
    assert row.perm == "NET" and row.status == P.PROVIDED


def test_a_guarded_export_is_partial_and_names_the_macro():
    row = one("#ifdef CONFIG_DUNEOS_DRV_WIFI\n"
              '    SYM("pipe", x),\n#endif\n')
    assert row.status == P.PARTIAL
    assert row.condition == "CONFIG_DUNEOS_DRV_WIFI"


def test_a_libdune_definition_resolves_with_source_libdune():
    row = one("", {"libdune_x.c": "int pipe(int fds[2])\n{\n    return 0;\n}\n"})
    assert row.status == P.PROVIDED and row.source == "libdune"


def test_a_clean_header_probe_is_provided_from_the_header():
    row = one(probe={"compiles": True, "declared_by": "unistd.h",
                     "undefined": []})
    assert row.status == P.PROVIDED and row.source == "header"


def test_an_undefined_symbol_nothing_provides_is_absent():
    row = one(probe={"compiles": True, "declared_by": "unistd.h",
                     "undefined": ["pipe", "__nobody"]})
    assert row.status == P.ABSENT and "__nobody" in row.missing


def test_a_header_that_does_not_compile_is_absent():
    row = one(probe={"compiles": False, "undefined": []})
    assert row.status == P.ABSENT and "unistd.h" in row.missing


def test_an_undeclared_but_linkable_interface_shows_its_source():
    row = one('    SYM_P("pipe", x, DUNEOS_PERM_NET),\n',
              probe={"compiles": False, "undefined": []})
    assert row.status == P.ABSENT
    assert row.source == "kernel" and row.perm == "NET"
    assert "declare the prototype itself" in row.missing
    row = one("", {"libdune_x.c": "int pipe(int fds[2])\n{\n    return 0;\n}\n"},
              probe={"compiles": False, "undefined": []})
    assert row.status == P.ABSENT and row.source == "libdune"


def test_nothing_providing_an_undeclared_interface_leaves_the_source_empty():
    row = one(probe={"compiles": False, "undefined": []})
    assert row.source == "-" and "declare the prototype" not in row.missing


def test_a_missing_header_is_told_apart_from_an_undeclared_name():
    gone = one(probe={"compiles": False, "undefined": [], "header_missing": True})
    here = one(probe={"compiles": False, "undefined": []})
    assert "missing from the toolchain" in gone.missing
    assert "missing from the toolchain" not in here.missing
    assert "not declared by <unistd.h>" in here.missing


def test_the_legend_separates_linkable_from_refused_absent_rows():
    page = blob(P.PAGE)
    assert "declares the prototype itself and loads" in page


def test_a_non_standard_declaring_header_is_partial():
    row = one('    SYM("pipe", x),\n', probe={
        "compiles": True, "declared_by": "duneos/x.h", "undefined": ["pipe"]})
    assert row.status == P.PARTIAL and "duneos/x.h" in row.missing


def test_a_partial_note_cannot_mask_absence():
    text = CATALOG_TEXT + 'notes:\n  pipe:\n    partial: "almost"\n'
    with pytest.raises(P.CatalogError):
        one("", catalog=text)


def test_spawn_is_mapped_and_fork_exec_are_answered_in_prose():
    page = blob(P.PAGE)
    rows = committed_rows()
    for name in ("posix_spawn", "waitpid", "getpid"):
        assert rows[name][4] != P.ABSENT, name
    section = page.split("## fork and exec", 1)[1].split("\n## ", 1)[0]
    for word in ("fork", "posix_spawn"):
        assert word in section
    assert "fork" not in rows and "execve" not in rows


def test_sockets_are_classified():
    rows = committed_rows()
    assert rows["socket"][4] == P.PROVIDED
    assert rows["socket"][7] == ""
    assert rows["socket"][6] == "NET"
    assert rows["connect"][4] == P.PARTIAL
    assert rows["connect"][7] == "CONFIG_DUNEOS_DRV_WIFI"
    assert rows["poll"][4] == P.PROVIDED
    assert rows["poll"][5] == "kernel"
    assert "NET" not in rows["poll"] and "CONFIG_DUNEOS_DRV_WIFI" not in rows["poll"]
    assert rows["select"][5] == "kernel" and rows["select"][7] == ""


def test_the_committed_page_matches_a_fresh_generation(tmp_path):
    fresh = tmp_path / "page.md"
    fresh.write_text(P.generate(*inputs()))
    assert fresh.read_text() == blob(P.PAGE)


def test_the_page_comparison_can_fail(tmp_path):
    symbols, libdune, catalog, probe, libc, suite_files, results = inputs()
    kept = "\n".join(l for l in symbols.splitlines()
                     if 'SYM("sem_post"' not in l)
    assert kept != symbols
    assert P.generate(kept, libdune, catalog, probe, libc,
                      suite_files, results) != blob(P.PAGE)


def test_the_page_holds_no_date_or_timestamp():
    page = blob(P.PAGE)
    assert not re.search(r"\b\d{4}-\d{2}-\d{2}\b", page)
    assert not re.search(r"\b\d{1,2}:\d{2}(:\d{2})?\b", page)
    assert not re.search(r"\b(?:generated|updated) (?:on|at)\b", page, re.I)


def test_the_units_follow_the_public_profile_tables():
    entries = {e.name: e for e in P.load_catalog(blob(P.CATALOG))}
    assert entries["sin"].level == "PSE52"
    assert entries["towupper"].level == "PSE52"
    assert entries["fgetwc"].unit == "POSIX_C_LANG_WIDE_CHAR"
    assert entries["dup2"].level == "PSE52" and entries["fcntl"].level == "PSE52"
    assert entries["sigsetjmp"].unit == "POSIX_SIGNAL_JUMP"
    assert entries["sigsetjmp"].level == "PSE51"
    assert entries["longjmp"].unit == "POSIX_C_LANG_JUMP"
    assert "mprotect" not in entries
    assert entries["aio_read"].level == "PSE52"


def test_the_profile_counts_follow_the_rows():
    page = blob(P.PAGE)
    rows = committed_rows()
    scopes = {"PSE51": ("PSE51",), "PSE52": ("PSE51", "PSE52"),
              "EXT-SOCKETS": ("EXT-SOCKETS",), "EXT-SPAWN": ("EXT-SPAWN",),
              "EXT-TERMIOS": ("EXT-TERMIOS",), "DuneOS target": P.LEVELS}
    for level, scope in scopes.items():
        sel = [c for c in rows.values() if c[2] in scope]
        want = [sum(1 for c in sel if c[4] == s) for s in P.STATUSES]
        want.append(len(sel))
        line = next(l for l in page.splitlines() if l.startswith(f"| {level} |"))
        got = [int(x) for x in line.strip("| ").split(" | ")[1:]]
        assert got == want, level


def test_the_probe_record_covers_exactly_the_catalog():
    names = {e.name for e in P.load_catalog(blob(P.CATALOG))}
    assert set(json.loads(blob(P.PROBE))["interfaces"]) == names


def test_the_probe_record_names_its_toolchain():
    assert "gcc" in json.loads(blob(P.PROBE))["toolchain"]


def test_a_fresh_probe_matches_the_record(tmp_path):
    try:
        tc = P.find_compiler()
    except P.ProbeUnavailable:
        pytest.skip("xtensa-esp32s3-elf-gcc not found: cannot re-probe")
    entries = P.load_catalog(blob(P.CATALOG))
    fresh = P.run_probe(entries, tc, tmp_path)
    recorded = json.loads(blob(P.PROBE))
    assert fresh["toolchain"] == recorded["toolchain"]
    assert fresh["interfaces"] == recorded["interfaces"]


def test_probe_without_a_toolchain_fails_loudly(monkeypatch, capsys):
    def missing():
        raise P.ProbeUnavailable("xtensa-esp32s3-elf-gcc not found")
    monkeypatch.setattr(P, "find_compiler", missing)
    assert cli_exit(["posix", "--probe"]) not in (0, None)
    assert "xtensa-esp32s3-elf-gcc" in capsys.readouterr().err


def test_posix_check_passes_on_the_committed_tree():
    assert cli_exit(["posix", "--check"]) == 0


def test_posix_check_fails_on_a_stale_page(tmp_path):
    stale = tmp_path / "stale.md"
    stale.write_text(blob(P.PAGE) + "drift\n")
    assert cli_exit(["posix", "--check", "--out", str(stale)]) not in (0, None)


def test_posix_writes_the_page(tmp_path):
    out = tmp_path / "page.md"
    assert cli_exit(["posix", "--out", str(out)]) == 0
    assert out.read_text() == blob(P.PAGE)


def test_the_verb_reference_lists_posix():
    assert "| `posix`" in blob("docs/dev/dbt/overview.md")


def test_the_docs_are_wired_in():
    nav = blob("mkdocs.yml").splitlines()
    abi = next(i for i, l in enumerate(nav) if "dev/abi.md" in l)
    page = next(i for i, l in enumerate(nav) if "dev/posix-conformance.md" in l)
    indent = len(nav[abi]) - len(nav[abi].lstrip())
    assert len(nav[page]) - len(nav[page].lstrip()) == indent
    assert not any(len(l) - len(l.lstrip()) < indent and l.strip()
                   for l in nav[min(abi, page):max(abi, page)])
    changelog = blob("CHANGELOG.md")
    entry = next(p for p in changelog.split("\n- ") if "POSIX-01" in p)
    assert "ABI unchanged" in entry


def test_the_roadmap_targets_pse52_plus_extensions():
    roadmap = blob("project/roadmap/workstreams.md")
    assert "PSE51/PSE52 interface" not in roadmap
    lines = roadmap.splitlines()
    target = next(l for l in lines if l.startswith("The target is a **named"))
    for word in ("PSE52", "sockets", "posix_spawn", "POSIX-05",
                 "extended by need", "PSE53 is not the target"):
        assert word in target, word
    bullet = next(l for l in lines if l.startswith("- [x] **POSIX-01"))
    assert "PSE52 + sockets + spawn" in bullet
    assert "docs/dev/posix-conformance.md" in bullet
    seven = next(l for l in lines if l.startswith(("- [ ] **POSIX-07", "- [~] **POSIX-07", "- [x] **POSIX-07")))
    assert "PSE52 + sockets + spawn" in seven


def test_the_page_documents_how_to_add_an_interface():
    section = blob(P.PAGE).split("## Adding an interface", 1)[1]
    assert "posix_profile.yaml" in section and "dbt posix --probe" in section


def test_the_docs_link_the_page():
    for doc in ("docs/dev/the-sdk.md", "docs/dev/writing-an-app.md"):
        assert "posix-conformance.md" in blob(doc), doc


# --- POSIX-07: the suite outcome in the table ---------------------------------

SUITE_SRC = {
    "apps/user/posix_suite/x/x.c": (
        'PSX_CASE(c_ok, "pipe")\n{\n}\n'
        'PSX_CASE(c_two, "pipe")\n{\n}\n'
        'PSX_MAIN("posixts_x", t)\n'),
}
SYNTH_PROBE = {"toolchain": "test", "interfaces": {
    "pipe": {"compiles": True, "declared_by": "unistd.h", "undefined": ["pipe"]},
    "gone": {"compiles": True, "declared_by": "unistd.h", "undefined": ["gone", "__nobody"]}}}
SYNTH_CATALOG = """\
groups:
  - unit: U_TEST
    level: PSE51
    headers:
      unistd.h: [pipe, gone]
"""
EXPORT = '    SYM("pipe", x),\n'


def synth_results(board_cases, digest=None, boards=("b1",), src=None):
    from dbt import posix_suite as S
    src = src or SUITE_SRC
    digest = digest or S.app_digests(src, S.parse_suite(src))["posixts_x"]
    return json.dumps({"version": 1, "boards": {
        b: {"apps": {"posixts_x": {"digest": digest, "cases": board_cases}}}
        for b in boards}})


def synth_page(results, src=None, export=EXPORT):
    return P.generate(export, {}, SYNTH_CATALOG, json.dumps(SYNTH_PROBE), "",
                      src or SUITE_SRC, results)


def test_a_passing_suite_shows_pass_per_board():
    page = synth_page(synth_results({"c_ok": "PASS", "c_two": "PASS"}, boards=("b1", "b2")))
    row = table(page)["pipe"]
    assert row[4] == P.PROVIDED and row[9:] == ["pass", "pass"]
    assert "Suite b1 |" in page and "Suite b2 |" in page
    assert "| b1 | 1 | 1 |" in page


def test_a_failing_case_downgrades_provided_and_names_case_and_board():
    page = synth_page(synth_results({"c_ok": "PASS", "c_two": "FAIL"}))
    row = table(page)["pipe"]
    assert row[4] == P.PARTIAL and row[9] == "fail"
    assert "c_two" in row[8] and "b1" in row[8]


def test_a_result_never_upgrades_a_status():
    page = synth_page(synth_results({"c_ok": "PASS", "c_two": "PASS"}), export="")
    assert table(page)["pipe"][4] == P.ABSENT
    page = synth_page(synth_results({"c_ok": "FAIL", "c_two": "FAIL"}), export="")
    assert table(page)["pipe"][4] == P.ABSENT
    assert table(page)["gone"][4] == P.ABSENT


def test_unresolved_and_unsupported_are_shown_and_do_not_downgrade():
    page = synth_page(synth_results({"c_ok": "UNSUPPORTED", "c_two": "PASS"}))
    row = table(page)["pipe"]
    assert row[4] == P.PROVIDED and row[9] == "unsupported"
    page = synth_page(synth_results({"c_ok": "UNRESOLVED", "c_two": "PASS"}))
    assert table(page)["pipe"][9] == "unresolved"


def test_a_row_no_case_names_is_untested():
    page = synth_page(synth_results({"c_ok": "PASS", "c_two": "PASS"}))
    assert table(page)["gone"][9] == "untested"


def test_a_result_for_changed_sources_is_stale_never_pass():
    page = synth_page(synth_results({"c_ok": "PASS", "c_two": "PASS"}, digest="0" * 16))
    row = table(page)["pipe"]
    assert row[9] == "untested (stale)" and row[4] == P.PROVIDED
    assert "| b1 | 0 | 0 |" in page


def test_a_stale_failure_is_not_held_against_the_row():
    page = synth_page(synth_results({"c_ok": "FAIL", "c_two": "FAIL"}, digest="0" * 16))
    assert table(page)["pipe"][4] == P.PROVIDED


def test_the_page_changes_when_a_recorded_result_changes():
    one = synth_page(synth_results({"c_ok": "PASS", "c_two": "PASS"}))
    two = synth_page(synth_results({"c_ok": "FAIL", "c_two": "PASS"}))
    assert one != two


def test_without_a_recorded_board_the_page_says_so():
    page = synth_page('{"version": 1, "boards": {}}')
    assert "No suite run is recorded yet." in page
    assert "| Suite " not in page


def test_the_page_without_suite_inputs_has_no_suite_section():
    page = P.generate(EXPORT, {}, SYNTH_CATALOG, json.dumps(SYNTH_PROBE))
    assert "conformance suite" not in page
