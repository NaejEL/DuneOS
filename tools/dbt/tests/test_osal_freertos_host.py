"""OSAL-05 AC10 — the conformance suite runs on upstream FreeRTOS-Kernel's GCC/Posix port.

`third_party/freertos-kernel` is a pinned submodule that the host suite builds and no
target image does; `tests/host/Makefile` runs `test_osal_conformance_freertos` and fails,
naming the submodule, when it is not checked out. Files are read from the git index
(LEG-38); the run itself is `make -C tests/host test`.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SUBMODULE = "third_party/freertos-kernel"
MAKEFILE = "tests/host/Makefile"
TARGET_BUILD_FILES = ("CMakeLists.txt", "sources.cmake", "setup.cmake", "arch.cmake")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout.decode(errors="replace")


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def references_in_target_builds(files):
    """Target build files (CMake) that name the submodule: there must be none."""
    return [path for path, text in files.items()
            if path.rsplit("/", 1)[-1] in TARGET_BUILD_FILES and "freertos-kernel" in text]


def test_the_kernel_is_a_pinned_submodule():
    entry = git("ls-files", "-s", "--", SUBMODULE).split()
    assert entry and entry[0] == "160000", "third_party/freertos-kernel is not a gitlink"
    modules = blob(".gitmodules")
    assert f"path = {SUBMODULE}" in modules
    assert "url = https://github.com/FreeRTOS/FreeRTOS-Kernel" in modules


def test_the_host_makefile_runs_the_suite_and_names_a_missing_submodule():
    text = blob(MAKEFILE)
    assert re.search(r"^TESTS \+=.*\btest_osal_conformance_freertos\b", text, re.M)
    assert "$(FRT_SRCS):" in text
    guard = text.split("$(FRT_SRCS):", 1)[1].split("\n\n", 1)[0]
    assert "third_party/freertos-kernel" in guard
    assert "exit 1" in guard


def test_the_run_skips_nothing_and_includes_the_scheduler_tests():
    runner = blob("tests/host/test_osal_conformance_freertos.c")
    assert 'osal_conf_run("test_osal_conformance_freertos", false)' in runner


def test_no_target_build_file_names_the_submodule():
    files = {path: blob(path) for path in git("ls-files").split("\n")
             if path.rsplit("/", 1)[-1] in TARGET_BUILD_FILES
             and not path.startswith(("third_party/", "tests/", "apps/", "docs/"))}
    assert files, "found no build files to scan"
    assert references_in_target_builds(files) == []


def test_a_build_file_that_names_it_is_caught():
    files = {"kernel/duneos_kernel/sources.cmake": 'list(APPEND S "third_party/freertos-kernel/tasks.c")\n',
             "kernel/duneos_kernel/src/x.c": "freertos-kernel\n"}
    assert references_in_target_builds(files) == ["kernel/duneos_kernel/sources.cmake"]


def test_a_skip_in_a_run_that_includes_the_scheduler_fails_the_run():
    runner = blob("tests/host/osal_conformance_runner.c")
    assert "t->tag == OSAL_CONF_portable || !skip_scheduler" in runner
    assert "bad_skips" in runner.split("return (failed", 1)[1].split(";", 1)[0]
