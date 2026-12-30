"""HAL-LL-01 AC6 — the LL functions DuneOS uses are a tracked list (ADR 085).

hal/*_ll.h is not a stable interface: 6.1 removed and re-typed several LEDC and ADC functions.
project/hal-ll-surface.yaml names every `*_ll_*` function and `*_LL_*` macro the code under
arch/ uses and the chips that carry it, so an ESP-IDF bump re-reads exactly those names. Adding
or removing a call without changing the list fails here. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
SURFACE_PATH = "project/hal-ll-surface.yaml"

LOWER = re.compile(r"\b[a-z][a-z0-9]*(?:_[a-z0-9]+)*?_ll_[a-z0-9_]+\b")
UPPER = re.compile(r"\b[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)*?_LL_[A-Z0-9_]+\b")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def used_names(files: dict[str, str]) -> set[str]:
    names: set[str] = set()
    for path, text in files.items():
        if path.startswith("arch/") and path.endswith((".c", ".h")):
            code = strip_comments(text)
            names |= set(LOWER.findall(code)) | set(UPPER.findall(code))
    return names


def compare(used: set[str], listed: set[str]) -> list[str]:
    return ([f"{n}: used by arch/ and not in {SURFACE_PATH}" for n in sorted(used - listed)]
            + [f"{n}: in {SURFACE_PATH} and used nowhere under arch/" for n in sorted(listed - used)])


def check_entries(doc: dict) -> list[str]:
    chips = set(doc.get("chips") or [])
    problems = []
    for name, named in sorted((doc.get("surface") or {}).items()):
        if not named or not set(named) <= chips:
            problems.append(f"{name}: names {named!r}, which is not a non-empty subset of {sorted(chips)}")
    return problems


def git(*args: str) -> bytes:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout


def index_files() -> dict[str, str]:
    out = {}
    for line in git("ls-files", "-s", "--", "arch").decode().splitlines():
        meta, _, path = line.partition("\t")
        mode, sha, _stage = meta.split()
        if mode != "160000" and path.endswith((".c", ".h")):
            out[path] = git("cat-file", "blob", sha).decode(errors="replace")
    return out


def tracked_list() -> dict:
    blob = git("show", f":{SURFACE_PATH}").decode()
    return yaml.safe_load(blob)


def test_a_call_added_or_removed_without_the_list_fails():
    listed = {"ledc_ll_set_hpoint", "LEDC_LL_GET_HW"}
    code = {"arch/x/hal/a.c": "void f(void){ ledc_ll_set_hpoint(); x = LEDC_LL_GET_HW(0); }"}
    assert compare(used_names(code), listed) == []

    added = {"arch/x/hal/a.c": code["arch/x/hal/a.c"] + "\nvoid g(void){ ledc_ll_set_duty_start(); }"}
    assert compare(used_names(added), listed) == [
        f"ledc_ll_set_duty_start: used by arch/ and not in {SURFACE_PATH}"]

    removed = {"arch/x/hal/a.c": "void f(void){ ledc_ll_set_hpoint(); }"}
    assert compare(used_names(removed), listed) == [
        f"LEDC_LL_GET_HW: in {SURFACE_PATH} and used nowhere under arch/"]


def test_a_name_in_a_comment_or_outside_arch_is_not_a_use():
    files = {"arch/x/hal/a.c": "/* ledc_ll_set_hpoint */ // gpio_ll_get_level\nint x;",
             "kernel/k.c": "void f(void){ ledc_ll_set_hpoint(); }"}
    assert used_names(files) == set()


def test_a_header_named_with_several_words_is_seen():
    code = "adc_oneshot_ll_start(u, true); mipi_dsi_host_ll_enable_bta(DW_GDMA_LL_GET_HW(0), true);"
    assert used_names({"arch/x/hal/a.c": code}) == {
        "adc_oneshot_ll_start", "mipi_dsi_host_ll_enable_bta", "DW_GDMA_LL_GET_HW"}


def test_a_peripheral_named_in_several_words_is_seen():
    files = {"arch/x/hal/a.c": "int f(void){ usb_wrap_ll_reset_register(); return USB_SERIAL_JTAG_LL_INTR_MASK; }"}
    assert used_names(files) == {"usb_wrap_ll_reset_register", "USB_SERIAL_JTAG_LL_INTR_MASK"}


def test_an_entry_must_name_known_chips():
    doc = {"chips": ["esp32", "esp32s3"], "surface": {
        "good_ll_a": ["esp32"], "bad_ll_b": [], "bad_ll_c": ["esp32c3"]}}
    assert [p.split(":")[0] for p in check_entries(doc)] == ["bad_ll_b", "bad_ll_c"]


def test_the_tracked_list_equals_the_ll_names_the_code_uses():
    doc = tracked_list()
    assert compare(used_names(index_files()), set(doc["surface"])) == []


def test_every_entry_of_the_tracked_list_names_the_chips_that_carry_it():
    assert check_entries(tracked_list()) == []
