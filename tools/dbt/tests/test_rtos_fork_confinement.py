"""WIFI-BLOB-02 AC9 — ADR 078 class C: the Espressif-only FreeRTOS identifiers
stay in the files that carry them today.

A ratchet: `xTaskCreatePinnedToCore`, `xTaskCreateStaticPinnedToCore`,
`xPortGetCoreID`, `xTaskGetStackStart`, `portMUX_TYPE` and `portENTER_CRITICAL(`
are the parts of ESP-IDF's FreeRTOS that upstream's kernel does not have. A file
outside the allowlist that starts using one makes this red. Files are read from
the git index (LEG-38).

The spec named five places (osal_freertos.c, osal.h, loader.c, drv_gpio.c,
arch/**). Writing the ratchet found four more drivers that already hold a
`portMUX_TYPE` of their own; they are listed here so the ratchet matches the
tree it was written against, and each is a candidate for `osal_spinlock_t`.
"""

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import port_inventory  # noqa: E402

FORK = re.compile(
    r"\b(?:xTaskCreatePinnedToCore|xTaskCreateStaticPinnedToCore|xPortGetCoreID"
    r"|xTaskGetStackStart|portMUX_TYPE)\b|\bportENTER_CRITICAL\(")

# The ESP-IDF flavour of the backend headers (OSAL-05B, AC9; osal_freertos_esp.c names none
# of them and so earns no place), then the files stage D has not purged yet.
STANDARD_PART = "kernel/duneos_kernel/src/osal_freertos.c"
ALLOWED_FILES = frozenset({
    "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_backend.h",
    "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_freertos_port.h",
    # The image on DuneOS's own scheduler: its critical sections nest with ESP-IDF's, so they are the same ones.
    "kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched/duneos/osal_backend.h",
    "kernel/duneos_kernel/src/diag/osal_conformance_target.c",
})
# The adapter that answers these calls over that scheduler (platform/esp_idf/sched/ledger.yaml).
ALLOWED_PREFIXES = ("platform/esp_idf/sched/",)
SCANNED = (".c", ".h")
SKIPPED_PREFIXES = ("tests/", "third_party/", "apps/", "docs/", "specs/", "project/")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    return git("cat-file", "blob", git("ls-files", "-s", "--", path).split()[1])


def is_allowed(path):
    return path in ALLOWED_FILES or path.startswith(ALLOWED_PREFIXES)


def offenders(paths, read):
    """Scanned files outside the allowlist that name a fork identifier outside a comment."""
    found = []
    for path in paths:
        if not path.endswith(SCANNED) or path.startswith(SKIPPED_PREFIXES):
            continue
        if is_allowed(path):
            continue
        if FORK.search(port_inventory.strip_c_comments(read(path))):
            found.append(path)
    return found


def test_no_file_outside_the_allowlist_names_a_fork_identifier():
    tracked = [p for p in git("ls-files").split("\n") if p]
    assert offenders(tracked, blob) == []


def test_the_allowlist_still_earns_its_place():
    tracked = set(git("ls-files").split("\n"))
    for path in sorted(ALLOWED_FILES):
        assert path in tracked, f"{path} is allowlisted but not tracked"
        assert FORK.search(port_inventory.strip_c_comments(blob(path))), (
            f"{path} no longer names a fork identifier: take it off the allowlist")


def test_the_standard_api_part_of_the_backend_names_none_of_them():
    assert not FORK.search(port_inventory.strip_c_comments(blob(STANDARD_PART)))


def test_osal_h_names_none_of_them():
    text = blob("kernel/duneos_kernel/include/duneos/osal.h")
    assert not FORK.search(port_inventory.strip_c_comments(text))


def test_a_constructed_file_outside_the_list_fails():
    files = {
        "kernel/duneos_kernel/src/new_driver.c":
            "static portMUX_TYPE s = portMUX_INITIALIZER_UNLOCKED;\n",
        "kernel/duneos_kernel/src/other.c":
            "void f(void) { portENTER_CRITICAL(&m); }\n",
    }
    assert offenders(files, files.__getitem__) == sorted(files)


def test_each_identifier_is_caught():
    for ident in ("xTaskCreatePinnedToCore(", "xTaskCreateStaticPinnedToCore(",
                  "xPortGetCoreID()", "xTaskGetStackStart(t)", "portMUX_TYPE m",
                  "portENTER_CRITICAL(&m)"):
        files = {"kernel/x.c": f"void g(void){{ {ident}; }}\n"}
        assert offenders(files, files.__getitem__) == ["kernel/x.c"], ident


def test_comments_and_strings_of_other_names_do_not_count():
    files = {
        "kernel/a.c": "/* portMUX_TYPE is the fork's */\n// xPortGetCoreID\nint x;\n",
        "kernel/b.c": "int portMUX_TYPE_count; int myxPortGetCoreID;\n",
    }
    assert offenders(files, files.__getitem__) == []


def test_the_standard_part_is_not_on_the_allowlist():
    files = {STANDARD_PART: "xTaskCreatePinnedToCore(f, n, d, a, p, &h, 1);\n"}
    assert offenders(files, files.__getitem__) == [STANDARD_PART]


def test_an_allowlisted_path_is_not_reported():
    files = {"kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_freertos_port.h": "xPortGetCoreID();\n"}
    assert offenders(files, files.__getitem__) == []


def test_the_hal_files_are_off_the_list_since_the_purge():
    files = {"arch/xtensa_esp32s3/hal/new.c": "portMUX_TYPE m;\n"}
    assert offenders(files, files.__getitem__) == ["arch/xtensa_esp32s3/hal/new.c"]
