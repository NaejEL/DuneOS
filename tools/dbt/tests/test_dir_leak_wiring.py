"""A directory an app leaves open is closed when the app ends, and the wiring that does it
cannot disappear unseen.

The supervisor cannot be built on the host, so this reads the sources from the git index
(LEG-38) and asks that: the opendir wrappers tag the handle, the closedir wrappers refuse a
handle the table no longer holds (so a reaped one cannot consume another stream's SD hold),
the slot's reap runs after its threads are gone and before the slot is freed, and a captured
run's end reaps its own handles.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
KERNEL = "kernel/duneos_kernel/src/"
_COMMENTS = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def source(rel):
    sha = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", KERNEL + rel],
                         capture_output=True, check=True).stdout.decode().split()[1]
    text = subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", sha],
                          capture_output=True, check=True).stdout.decode(errors="replace")
    return _COMMENTS.sub("", text)


def function(text, name):
    m = re.search(r"\n(?:static\s+)?[\w\s\*]+?\b" + name + r"\s*\([^)]*\)\s*\{", text)
    assert m, name
    depth, i = 0, m.end() - 1
    while True:
        depth += text[i] == "{"
        depth -= text[i] == "}"
        i += 1
        if depth == 0:
            return text[m.start():i]


def test_both_opendir_wrappers_tag_the_handle_inside_the_io_section():
    for rel, name in (("symbols.c", "duneos_opendir"), ("api.c", "api_opendir")):
        body = function(source(rel), name)
        tag = body.index("duneos_supervisor_track_dir(d)")
        assert body.index("duneos_supervisor_io_enter()") < tag
        assert tag < body.rindex("duneos_supervisor_io_leave()")


def test_both_closedir_wrappers_refuse_a_handle_the_table_no_longer_holds():
    for rel, name in (("symbols.c", "duneos_closedir"), ("api.c", "api_closedir")):
        body = function(source(rel), name)
        check = body.index("duneos_vfs_dir_is_open(")
        assert check < body.index("sd_admin_dir_unbind(")
        assert "EBADF" in body[check:body.index("sd_admin_dir_unbind(")]


def test_the_slots_directories_are_reaped_after_its_threads_and_before_it_is_freed():
    sup = source("supervisor.c")
    threads = sup.index("threads_reap(slot, slot_gen, name)")
    reap = sup.index("dirs_reap(slot, false)", threads)
    freed = sup.index("slot->active             = false", threads)
    assert threads < reap < freed


def test_a_captured_run_reaps_its_own_handles_when_it_ends():
    body = function(source("supervisor.c"), "duneos_supervisor_captured_leave")
    assert "dirs_reap(slot, true)" in body


def test_every_reaped_handle_releases_its_sd_hold_once():
    sup = source("supervisor.c")
    body = function(sup, "dir_reaped")
    assert "sd_admin_release(sd_admin_dir_unbind(dir))" in body
    assert "duneos_vfs_dir_reap(v, duneos_vfs_dir_owner(slot, true), dir_reaped)" in sup
