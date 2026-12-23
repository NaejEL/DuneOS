"""POSIX-07 - the conformance suite: its sources, its output contract, its recording.

Every repository input is read from the git index (LEG-38). The behaviour of
the cases themselves is the host suites (`make -C tests/host test`, the
`posix_suite/run_*` oracle and `test_psx_harness`) and the board script.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, manifest, posix_inventory as P, posix_suite as S, shell  # noqa: E402

SUITE = S.SUITE_DIR
NINE_AREAS = ("threads", "sync", "time", "fs", "fdio", "signals", "spawn", "sockets", "libc")
HOST_AREAS = ("threads", "sync", "time", "fs", "libc")
FS_READ, NET = 32, 16
NETWORK_AREAS = ("sockets", "ifaces")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode()


def blob(path):
    return git("show", f":{path}")


def indexed(prefix):
    return {n: blob(n) for n in git("ls-files", prefix).split()
            if n.endswith((".c", ".h", ".yaml"))}


@pytest.fixture(scope="module")
def files():
    return indexed(SUITE)


@pytest.fixture(scope="module")
def suite(files):
    return S.parse_suite(files)


@pytest.fixture(scope="module")
def rows():
    libdune = {n: blob(n) for n in git("ls-files", "libdune/src").split() if n.endswith(".c")}
    return P.classify(P.load_catalog(blob(P.CATALOG)),
                      blob("kernel/duneos_kernel/src/symbols.c"), libdune,
                      json.loads(blob(P.PROBE)), blob(P.LIBC_POLICY))


def areas(files):
    return sorted({p.split("/")[3] for p in files
                   if p.count("/") >= 4 and p.split("/")[3] != "harness"})


def cli_exit(argv):
    try:
        cli.main(argv)
    except SystemExit as exc:
        return exc.code
    return 0


# --- AC1 ------------------------------------------------------------------


def test_no_gpl_licensed_test_code_is_in_the_suite(files):
    pattern = re.compile(r"GPL-2|GNU General Public License.*version 2|Open POSIX|ltp")
    texts = dict(files)
    texts.update(indexed("tests/host/posix_suite"))
    offenders = [p for p, t in texts.items() if pattern.search(t)]
    assert offenders == []


# --- AC2 ------------------------------------------------------------------


def test_every_area_has_a_parsing_manifest(files, suite, tmp_path):
    found = areas(files)
    assert set(NINE_AREAS) <= set(found)
    for area in found:
        d = tmp_path / area
        d.mkdir()
        (d / "duneos.yaml").write_text(files[f"{SUITE}/{area}/duneos.yaml"])
        m = manifest.load_manifest(d)
        assert m["category"] == "tools", area
        assert m["permissions"] & FS_READ, f"{area} cannot read its argument file"
        assert m["heap_size"] <= 16384, area
        assert m["name"] in suite.apps, f"{area}: manifest name is not the PSX_MAIN app"
        assert suite.apps[m["name"]] == area
        assert m["sources"] == ["../harness/psx.c"] or area in NETWORK_AREAS
    assert len(suite.apps) == len(found)


def test_the_sockets_app_needs_the_network(files, tmp_path):
    (tmp_path / "duneos.yaml").write_text(files[f"{SUITE}/sockets/duneos.yaml"])
    m = manifest.load_manifest(tmp_path)
    assert m["permissions"] & NET
    assert m["requires"] == {"wifi": True}


def test_only_the_network_apps_declare_network_permission(files, tmp_path):
    for area in areas(files):
        if area in NETWORK_AREAS:
            continue
        d = tmp_path / area
        d.mkdir()
        (d / "duneos.yaml").write_text(files[f"{SUITE}/{area}/duneos.yaml"])
        assert not manifest.load_manifest(d)["permissions"] & NET, area


def test_a_suite_directory_without_a_manifest_is_the_harness(files):
    assert f"{SUITE}/harness/psx.c" in files
    assert f"{SUITE}/harness/duneos.yaml" not in files


# --- AC3 ------------------------------------------------------------------

CASE_LINE = S.CASE_LINE


def test_the_case_line_grammar_accepts_what_the_harness_prints():
    assert CASE_LINE.match("POSIXTS posixts_fs fs_tmp_file PASS open,close,read")
    assert CASE_LINE.match("POSIXTS posixts_fs fs_x FAIL stat l12 st.st_size == 11")
    assert CASE_LINE.match("POSIXTS a c UNSUPPORTED x ENOSYS")
    assert CASE_LINE.match("POSIXTS a c UNRESOLVED x l9 setup")
    assert not CASE_LINE.match("POSIXTS a c MAYBE x")
    assert not CASE_LINE.match("POSIXTS a c PASS 9bad")
    assert not CASE_LINE.match("POSIXTS a c PASS " + "x" * 3 + " " + "d" * 62)
    assert S.END_LINE.match("POSIXTS-END posixts_fs 6 0")
    assert not S.END_LINE.match("POSIXTS-END posixts_fs six 0")


def test_every_declared_interface_list_fits_a_line(suite):
    for c in suite.cases:
        line = f"POSIXTS {c.app} {c.id} PASS {','.join(c.ifaces)}"
        assert CASE_LINE.match(line), c.id
        assert len(line) < 230, f"{c.id}: {len(line)} chars overflow the harness line buffer"


def test_the_harness_carries_the_contract(files):
    text = files[f"{SUITE}/harness/psx.c"]
    assert '"POSIXTS %s %s %s %s%s%s"' in text
    assert '"POSIXTS-END %s %d %d"' in text
    assert "UNSUPPORTED" in text and "UNRESOLVED" in text


def test_the_harness_host_test_is_a_registered_suite():
    makefile = blob("tests/host/Makefile")
    assert "posix_suite/test_psx_harness" in makefile
    assert "test_psx_harness.c" in "\n".join(git("ls-files", "tests/host/posix_suite").split())


# --- AC4 ------------------------------------------------------------------


def test_the_suite_covers_the_inventory(suite, rows):
    assert S.coverage_problems(suite, rows) == []


def test_the_coverage_check_can_fail(files, rows):
    broken = dict(files)
    path = f"{SUITE}/sockets/sockets.c"
    broken[path] = broken[path].replace("inet_addr,inet_ntoa,inet_ntop,inet_pton,", "inet_addr,inet_ntoa,inet_ntop,")
    assert broken[path] != files[path]
    problems = S.coverage_problems(S.parse_suite(broken), rows)
    assert any("inet_pton" in p for p in problems)


def test_the_coverage_check_rejects_an_unknown_or_absent_name(files, rows):
    broken = dict(files)
    path = f"{SUITE}/sync/sync.c"
    broken[path] = broken[path].replace('"sem_init,sem_destroy,sem_post,sem_wait,sem_trywait,sem_getvalue"',
                                        '"sem_init,not_an_interface,fork"', 1)
    problems = S.coverage_problems(S.parse_suite(broken), rows)
    assert any("not_an_interface" in p for p in problems)
    assert any("fork" in p for p in problems)


def test_a_missing_case_table_entry_is_detected(files):
    tables = S.table_entries(files)
    declared = {}
    for c in S.parse_suite(files).cases:
        declared.setdefault(c.area, set()).add(c.id)
    for area, ids in declared.items():
        assert sorted(tables[area]) == sorted(ids), f"{area}: table and declarations differ"
        assert len(tables[area]) == len(set(tables[area]))


def helper_bodies(text, body):
    """Bodies of the file's own static helpers that `body` calls, one level deep."""
    out = ""
    for name in set(re.findall(r"\b(\w+)\b", body)):
        m = re.search(rf"^static [^\n;]*\b{name}\(.*?^}}", text, re.MULTILINE | re.DOTALL)
        if m:
            out += m.group(0)
    return out


def test_every_named_interface_is_called_in_its_case(files, suite):
    for c in suite.cases:
        text = files[f"{SUITE}/{c.area}/{c.area}.c"]
        start = text.index(f"({c.id},")
        end = text.find("PSX_CASE", start + 1)
        body = text[start:end if end > 0 else len(text)]
        body = re.sub(r'"[^"]*"', '""', body, count=2)
        body += helper_bodies(text, body)
        if c.board_only:
            body += text
        for name in c.ifaces:
            assert re.search(rf"\b{name}\b", body), f"{c.id} names {name} but never uses it"


def test_the_exclusion_list_carries_reasons():
    assert all(reason.strip() for reason in S.EXCLUDED.values())


# --- AC6 ------------------------------------------------------------------


def test_no_suite_app_ships_in_an_image(suite):
    names = set(suite.apps)
    for path in git("ls-files", "profiles", "boards").split():
        if path.endswith(("profile.yaml", "init.yaml")):
            text = blob(path)
            for name in names:
                assert not re.search(rf"\b{name}\b", text), f"{name} is in {path}"


# --- AC7 -----------------------------------------------------------------


def test_every_board_only_case_gives_its_reason(suite):
    for c in suite.cases:
        if c.board_only:
            assert len(c.board_only.strip()) > 10, c.id


def test_the_host_oracle_runs_the_core_areas(suite):
    for area in HOST_AREAS:
        mine = [c for c in suite.cases if c.area == area]
        assert mine and all(not c.board_only for c in mine), area
    board_only_areas = {c.area for c in suite.cases if c.board_only}
    assert board_only_areas == {"spawn"}


def test_every_area_is_built_by_the_host_suite(files):
    makefile = blob("tests/host/Makefile")
    line = re.search(r"^PSX_AREAS\s*:=(.*)$", makefile, re.MULTILINE).group(1).split()
    assert sorted(line) == areas(files)


# --- AC8 ------------------------------------------------------------------


def test_the_board_script_runs_every_app(suite, tmp_path):
    script = tmp_path / "posix-suite.yaml"
    script.write_text(blob(S.BOARD_SCRIPT))
    steps = shell.parse_script(script)
    runs = {s["command"]: s for s in steps if s["kind"] == "run"}
    for app, area in suite.apps.items():
        step = runs[f"run {app}"]
        assert step["status"] == "any"
        assert step["timeout"] <= 180
        assert [rx.pattern for rx in step["expect"]] == [rf"^POSIXTS-END {app} \d+ \d+$"]
    order = [s["command"] for s in steps if s["kind"] == "run" and s["command"].startswith("run posixts_")]
    assert order[-1] == "run posixts_sockets"
    kinds = [(s["kind"], s.get("command")) for s in steps]
    assert kinds[2] == ("run", "cat /proc/meminfo")
    assert ("run", "cat /proc/meminfo") in kinds[kinds.index(("run", "run posixts_sockets")):]
    assert steps[-1]["kind"] == "klog" and steps[-1]["alerts"] == "none"


def test_the_board_script_first_checks_every_suite_app_is_on_the_sd(tmp_path):
    script = tmp_path / "posix-suite.yaml"
    script.write_text(blob(S.BOARD_SCRIPT))
    steps = shell.parse_script(script)
    assert steps[0]["kind"] == "wait_prompt"
    listing = steps[1]
    assert listing["kind"] == "run" and listing["command"] == "ls /sd/apps"
    named = set()
    for rx in listing["expect"]:
        m = re.fullmatch(r"\\b(posixts_\w+)\\\.dap\\b", rx.pattern)
        assert m, rx.pattern
        named.add(m.group(1))
    shipped = {re.search(r"^name:\s*(\S+)", blob(p), re.MULTILINE).group(1)
               for p in git("ls-files", SUITE).split()
               if p.endswith("/duneos.yaml") and "/harness/" not in p}
    assert named == {n for n in shipped if n.startswith("posixts_")}
    assert len(named) == len(listing["expect"])


def test_the_suite_run_steps_deploy_with_the_one_existing_command():
    steps = "\n".join(P.SUITE_RUN_STEPS)
    assert "python3 tools/dbt.py buildall <sd>" in steps
    assert "deploy <sd>" not in steps


def test_the_board_script_checks_for_leftovers(tmp_path):
    script = tmp_path / "posix-suite.yaml"
    script.write_text(blob(S.BOARD_SCRIPT))
    commands = [s["command"] for s in shell.parse_script(script) if s["kind"] == "run"]
    assert "ls /tmp" in commands and "ps" in commands


# --- AC9 -----------------------------------------------------------------


def all_pass_transcript(suite, skip_end=(), skip_cases=()):
    lines = ["$ free", "total 1"]
    for app in sorted(suite.apps):
        lines.append(f"$ run {app}")
        for c in suite.cases:
            if c.app == app and c.id not in skip_cases:
                lines.append(f"POSIXTS {app} {c.id} PASS {','.join(c.ifaces)}\r")
        if app not in skip_end:
            lines.append(f"POSIXTS-END {app} 1 0\r")
        lines.append("[exit 0]")
    return "\n".join(lines) + "\n"


def record(tmp_path, transcript, board="m5stack-cardputer", extra=()):
    t = tmp_path / "suite.log"
    t.write_text(transcript)
    out = tmp_path / "results.json"
    rc = cli_exit(["posix", "--record", str(t), "--board", board, "--results", str(out), *extra])
    return rc, out


def test_recording_stores_the_transcript_cases(suite, tmp_path):
    transcript = all_pass_transcript(suite).replace(
        "POSIXTS posixts_fs fs_tmp_file PASS", "POSIXTS posixts_fs fs_tmp_file FAIL")
    rc, out = record(tmp_path, transcript)
    assert rc == 0
    data = json.loads(out.read_text())
    apps = data["boards"]["m5stack-cardputer"]["apps"]
    assert apps["posixts_fs"]["cases"]["fs_tmp_file"] == "FAIL"
    assert apps["posixts_fs"]["cases"]["fs_open_flags"] == "PASS"
    assert set(apps) == set(suite.apps)


def test_recording_twice_gives_identical_bytes(suite, tmp_path):
    transcript = all_pass_transcript(suite)
    _, out = record(tmp_path, transcript)
    first = out.read_bytes()
    record(tmp_path, transcript)
    assert out.read_bytes() == first


def test_an_app_without_an_end_line_is_unresolved(suite, tmp_path):
    rc, out = record(tmp_path, all_pass_transcript(suite, skip_end=("posixts_threads",)))
    assert rc == 0
    cases = json.loads(out.read_text())["boards"]["m5stack-cardputer"]["apps"]["posixts_threads"]["cases"]
    assert set(cases) == {c.id for c in suite.cases if c.app == "posixts_threads"}
    assert set(cases.values()) == {"UNRESOLVED"}


def test_a_case_a_finished_app_never_printed_is_unresolved(suite, tmp_path):
    rc, out = record(tmp_path, all_pass_transcript(suite, skip_cases=("thr_once",)))
    assert rc == 0
    apps = json.loads(out.read_text())["boards"]["m5stack-cardputer"]["apps"]
    assert apps["posixts_threads"]["cases"]["thr_once"] == "UNRESOLVED"
    assert apps["posixts_threads"]["cases"]["thr_exit"] == "PASS"


def test_an_unknown_board_is_refused(suite, tmp_path, capsys):
    rc, out = record(tmp_path, all_pass_transcript(suite), board="no-such-board")
    assert rc not in (0, None)
    assert "no-such-board" in capsys.readouterr().err
    assert not out.exists()


def test_a_case_no_source_declares_is_refused(suite, tmp_path, capsys):
    bad = all_pass_transcript(suite) + "POSIXTS posixts_fs fs_nope PASS stat\n"
    rc, out = record(tmp_path, bad)
    assert rc not in (0, None)
    assert "fs_nope" in capsys.readouterr().err
    assert not out.exists()


def test_recording_stores_the_source_digest_and_keeps_other_boards(suite, files, tmp_path):
    rc, out = record(tmp_path, all_pass_transcript(suite), board="lilygo-t-embed-cc1101",
                     extra=("--kernel", "abc1234"))
    assert rc == 0
    rc, _ = record(tmp_path, all_pass_transcript(suite), board="m5stack-cardputer")
    data = json.loads(out.read_text())
    assert set(data["boards"]) == {"lilygo-t-embed-cc1101", "m5stack-cardputer"}
    assert data["boards"]["lilygo-t-embed-cc1101"]["kernel"] == "abc1234"
    digests = S.app_digests(files, suite)
    for board in data["boards"].values():
        assert {a: v["digest"] for a, v in board["apps"].items()} == digests


def test_the_digest_covers_the_harness_and_the_area(files, suite):
    base = S.app_digests(files, suite)
    harness = dict(files)
    harness[f"{SUITE}/harness/psx.c"] += "\n"
    area = dict(files)
    area[f"{SUITE}/fs/fs.c"] += "\n"
    for app in suite.apps:
        assert S.app_digests(harness, suite)[app] != base[app]
    changed = {a for a in suite.apps if S.app_digests(area, suite)[a] != base[a]}
    assert changed == {"posixts_fs"}


def test_the_overview_documents_the_posix_flags():
    row = next(l for l in blob("docs/dev/dbt/overview.md").splitlines() if l.startswith("| `posix` |"))
    for flag in ("--record", "--board", "--results"):
        assert flag in row


# --- AC11 ----------------------------------------------------------------


def test_the_committed_results_describe_the_indexed_suite(files, suite):
    data = S.load_results(blob(S.RESULTS))
    declared = {a: {c.id for c in suite.cases if c.app == a} for a in suite.apps}
    for board, entry in data["boards"].items():
        assert (REPO_ROOT / "boards" / board / "board.yaml").is_file()
        for app, rec in entry["apps"].items():
            assert app in declared
            assert set(rec["cases"]) <= declared[app], f"{board}/{app} records an undeclared case"
            assert set(rec["cases"].values()) <= set(S.RESULT_NAMES)


def test_the_committed_page_is_current_with_the_results(files, tmp_path):
    inputs = (blob("kernel/duneos_kernel/src/symbols.c"),
              {n: blob(n) for n in git("ls-files", "libdune/src").split() if n.endswith(".c")},
              blob(P.CATALOG), blob(P.PROBE), blob(P.LIBC_POLICY), files, blob(S.RESULTS))
    assert P.generate(*inputs) == blob(P.PAGE)


# --- AC12 ----------------------------------------------------------------


def test_no_case_touches_what_a_bench_board_must_not_be_asked(files):
    sources = {p: t for p, t in files.items() if p.endswith(".c")}
    forbidden = re.compile(r"/dev/dsp|\breboot\b|usbmode|fwupd|sdctl|/flash\b")
    for path, text in sources.items():
        assert not forbidden.search(text), path
        for m in re.finditer(r"\d+\.\d+\.\d+\.\d+", text):
            assert m.group(0).startswith("127."), f"{path}: connects beyond loopback"
    assert 'open("/"' not in "".join(sources.values())


def test_the_suite_scratch_names_are_removed_by_their_cases(files):
    fs = files[f"{SUITE}/fs/fs.c"]
    assert "rmdir(sd)" in fs
    assert fs.count("unlink(") >= 6


# --- AC13 ----------------------------------------------------------------


def test_the_page_documents_running_the_suite():
    page = blob(P.PAGE)
    assert "tests/board/posix-suite.yaml" in page
    assert "posix --record" in page and "dbt.py posix`" in page
    assert "deploy" in page and "buildall" in page
    assert "posix-conformance.md" in blob("docs/testing.md")


def test_the_changelog_says_the_abi_is_unchanged():
    unreleased = blob("CHANGELOG.md").split("## [Unreleased]", 1)[1].split("\n## [", 1)[0]
    assert "POSIX-07" in unreleased and "ABI unchanged" in unreleased
