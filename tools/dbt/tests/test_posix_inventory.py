"""POSIX-01 - the PSE53 conformance inventory is generated and cannot drift.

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


def inputs():
    return (blob("kernel/duneos_kernel/src/symbols.c"), indexed_libdune(),
            blob(P.CATALOG), blob(P.PROBE))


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
    plan: "POSIX-99"
    headers:
      unistd.h: [pipe]
"""


def one(symbols="", libdune=None, probe=None, catalog=CATALOG_TEXT):
    probe = probe if probe is not None else {
        "compiles": True, "declared_by": "unistd.h", "undefined": ["pipe"]}
    record = {"toolchain": "test", "interfaces": {"pipe": probe}}
    rows = P.classify(P.load_catalog(catalog), symbols, libdune or {}, record)
    return rows[0]


def test_catalog_is_complete_and_well_formed():
    entries = P.load_catalog(blob(P.CATALOG))
    names = [e.name for e in entries]
    assert len(names) == len(set(names))
    assert all(e.header and e.unit and e.level in P.LEVELS for e in entries)
    level = {e.name: e.level for e in entries}
    for name in ("pthread_create", "pthread_cond_wait", "sem_post",
                 "clock_gettime"):
        assert level[name] == "PSE51"
    for name in ("opendir", "mkdir"):
        assert level[name] == "PSE52"
    for name in ("fork", "waitpid", "pipe", "socket"):
        assert level[name] == "PSE53"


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


def test_a_non_standard_declaring_header_is_partial():
    row = one('    SYM("pipe", x),\n', probe={
        "compiles": True, "declared_by": "duneos/x.h", "undefined": ["pipe"]})
    assert row.status == P.PARTIAL and "duneos/x.h" in row.missing


def test_a_partial_note_cannot_mask_absence():
    text = CATALOG_TEXT + 'notes:\n  pipe:\n    partial: "almost"\n'
    with pytest.raises(P.CatalogError):
        one("", catalog=text)


def test_a_by_design_note_on_a_resolvable_interface_is_an_error():
    text = CATALOG_TEXT + 'notes:\n  pipe:\n    by_design: "never"\n'
    with pytest.raises(P.CatalogError):
        one('    SYM("pipe", x),\n', catalog=text)


def test_the_process_model_is_absent_by_design():
    rows = committed_rows()
    for name in ("fork", "execl", "execle", "execlp", "execv", "execve",
                 "execvp"):
        cells = rows[name]
        assert cells[4] == P.BY_DESIGN, name
        assert "posix_spawn" in cells[8] and "POSIX-05" in cells[8], name


def test_networking_is_mapped_to_a_plan():
    rows = committed_rows()
    entries = P.load_catalog(blob(P.CATALOG))
    pointers = ("POSIX-06", "N3", "N4", "ADR 013")
    net = [e.name for e in entries if e.unit == "POSIX_NETWORKING"]
    assert "socket" in net
    for name in net:
        cells = rows[name]
        if cells[4] != P.PROVIDED:
            assert any(p in cells[8] for p in pointers), name
    assert rows["poll"][4] == P.PARTIAL
    assert "CONFIG_DUNEOS_DRV_WIFI" in rows["poll"][7]
    assert "N4" in rows["poll"][8] and "sockets only" in rows["poll"][8]
    assert rows["select"][4] in (P.PARTIAL, P.PROVIDED)


def test_the_committed_page_matches_a_fresh_generation(tmp_path):
    fresh = tmp_path / "page.md"
    fresh.write_text(P.generate(*inputs()))
    assert fresh.read_text() == blob(P.PAGE)


def test_the_page_comparison_can_fail(tmp_path):
    symbols, libdune, catalog, probe = inputs()
    kept = "\n".join(l for l in symbols.splitlines()
                     if 'SYM("pthread_join"' not in l)
    assert kept != symbols
    assert P.generate(kept, libdune, catalog, probe) != blob(P.PAGE)


def test_the_profile_counts_follow_the_rows():
    page = blob(P.PAGE)
    rows = committed_rows()
    scopes = {"PSE51": ("PSE51",), "PSE52": ("PSE51", "PSE52"),
              "PSE53": ("PSE51", "PSE52", "PSE53")}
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
    unreleased = changelog.split("## [Unreleased]", 1)[1].split("\n## [", 1)[0]
    added = unreleased.split("### Added", 1)[1].split("\n### ", 1)[0]
    entry = next(p for p in added.split("\n- ") if "POSIX-01" in p)
    assert "ABI unchanged" in entry


def test_the_roadmap_targets_pse53():
    roadmap = blob("ROADMAP.md")
    assert "PSE51/PSE52" not in roadmap
    bullet = next(l for l in roadmap.splitlines()
                  if l.startswith("- [x] **POSIX-01"))
    assert "PSE53" in bullet and "docs/dev/posix-conformance.md" in bullet
    seven = next(l for l in roadmap.splitlines()
                 if l.startswith("- [ ] **POSIX-07"))
    assert "PSE53 interfaces" in seven
    assert "absent by design" in roadmap and "posix_spawn" in roadmap
