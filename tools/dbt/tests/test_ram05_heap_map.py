"""RAM-05: the ESP32-S3's idle 48 KB, pinned from the git index (LEG-38).

The rules are functions over a source text, so each one is shown to fail on a planted
violation as well as to pass on the tree.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

HAL_C = "arch/xtensa_esp32s3/hal/hal_heap_map.c"
HAL_RP2350_C = "arch/rp2350/kernel/hal_none_kernel.c"    # says there is no pool
POLICY_H = "kernel/duneos_kernel/include/duneos/heap_map.h"
HAL_H = "kernel/duneos_kernel/include/duneos/hal_heap_map.h"
POOL_H = "kernel/duneos_kernel/include/duneos/chunk_pool.h"
STORE_H = "kernel/duneos_kernel/include/duneos/tmpfs_store.h"
VFS_TMP_C = "kernel/duneos_kernel/src/vfs_tmp.c"
BOOT_C = "kernel/duneos_boot/duneos_boot.c"
EXEC_PSRAM_H = "kernel/duneos_loader/include/duneos/exec_psram.h"
SOURCE_DIRS = ("kernel", "arch", "lib", "platform", "sdk", "libdune", "apps")

STATIC_ASSERT_MACROS = ("SOC_DIRAM_DRAM_HIGH", "SOC_DRAM_HIGH", "SOC_DMA_HIGH", "SOC_DROM_LOW")
TABLE_H = "arch/xtensa_esp32s3/hal/heap_esp32s3.h"

_COMMENTS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def sources():
    out = []
    for path in git("ls-files", "--", *SOURCE_DIRS).splitlines():
        if path.endswith((".c", ".h")):
            out.append(path)
    return out


def code(text, strings=True):
    """The text with comments blanked; string literals are kept unless asked."""
    def keep(m):
        s = m.group(0)
        return s if strings and s.startswith('"') else "\n" * s.count("\n")
    return _COMMENTS.sub(keep, text)


# ---- the rules ---------------------------------------------------------------

def version_guard_problems(text):
    problems = []
    src = code(text)
    if not re.search(r"#if\s+ESP_IDF_VERSION\s*!=\s*ESP_IDF_VERSION_VAL\(\s*6\s*,\s*1\s*,\s*1\s*\)"
                     r"\s*\n\s*#error", src):
        problems.append("no #error on an ESP-IDF version other than 6.1.1")
    for macro in STATIC_ASSERT_MACROS:
        if not re.search(r"_Static_assert\([^;]*\b%s\b" % macro, src):
            problems.append(f"no _Static_assert on {macro}")
    return problems


def region_address_problems(files):
    """Only hal_heap_map.c and exec_psram.h name the data-cache window."""
    return [path for path, text in files.items()
            if path not in (HAL_C, EXEC_PSRAM_H) and re.search(r"0x3c00", code(text), re.I)]


def pool_caller_problems(files):
    """Only vfs_tmp.c calls the chunk pool, and only it asks the HAL for the pool."""
    calls = re.compile(r"\b(?:chunk_pool_(?:init|alloc|release|owns)|hal_heap_map_pool)\s*\(")
    allowed = {VFS_TMP_C, POOL_H, HAL_C, HAL_RP2350_C, HAL_H}
    return [path for path, text in files.items()
            if path not in allowed and calls.search(code(text))]


def private_capability_problems(files):
    shift = re.compile(r"\b1[uU]?[lL]*\s*<<\s*(?:1[6-9]|2\d|3[01])\b")
    define_cap = re.compile(r"#\s*define\s+\w*CAP\w*\s+\(?\s*(?:1|0x)")
    bad = []
    for path, text in files.items():
        src = code(text)
        if shift.search(src) or define_cap.search(src):
            bad.append(path)
    return bad


def table_problems(text):
    """The heap's table for the chip: the 32 KB bank without EXEC or RETENTION, first under the condition the
    /tmp pool shares, and no row in the data-cache window."""
    src = code(text, strings=False)
    problems = []
    rows = re.findall(r"\{\s*S3_BANK\s*,\s*S3_BANK_END\s*,(.*?)\}\s*\}\s*,", src, re.S)
    if len(rows) != 2:
        problems.append("the bank has not its two rows, one per board kind")
    if any(re.search(r"S3_CODE|DHEAP_EXEC|DHEAP_RETENTION|S3_MAIN", row) for row in rows):
        problems.append("the bank is given for code or for the sleep hardware")
    if not re.search(r"#if HEAP_MAP_BANK_FIRST\(S3_DCACHE_KB, S3_PSRAM\)\s*\n\s*\{ S3_BANK,", src):
        problems.append("the bank is not first under HEAP_MAP_BANK_FIRST")
    if re.search(r"0x3C0", src, re.I):
        problems.append("the data-cache window is in the heap's table")
    return problems


# ---- the tree ----------------------------------------------------------------

def tree_files():
    return {path: blob(path) for path in sources()}


def test_the_version_guard_and_the_static_assertions_are_present():
    assert version_guard_problems(blob(HAL_C)) == []


def test_a_planted_missing_version_guard_is_caught():
    text = blob(HAL_C).replace("#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)",
                               "#if 0")
    assert any("#error" in p for p in version_guard_problems(text))


def test_a_planted_missing_static_assertion_is_caught():
    text = blob(HAL_C).replace("SOC_DMA_HIGH", "SOC_DMA_HIGH_X")
    assert version_guard_problems(text) == ["no _Static_assert on SOC_DMA_HIGH"]


def test_only_the_hal_and_exec_psram_name_the_data_cache_window():
    files = tree_files()
    assert HAL_C in files and EXEC_PSRAM_H in files
    assert region_address_problems(files) == []


def test_a_planted_second_name_for_the_window_is_caught():
    files = tree_files()
    files[POLICY_H] += "\n#define HEAP_MAP_POOL_LOW 0x3C000000u\n"
    assert region_address_problems(files) == [POLICY_H]
    files = tree_files()
    files[VFS_TMP_C] += "\nstatic const unsigned w = (0x3c00u << 16);\n"
    assert region_address_problems(files) == [VFS_TMP_C]


def test_only_vfs_tmp_calls_the_chunk_pool():
    assert pool_caller_problems(tree_files()) == []
    assert re.search(r"chunk_pool_alloc\(", code(blob(VFS_TMP_C)))
    assert re.search(r"hal_heap_map_pool\(", code(blob(VFS_TMP_C)))


def test_a_planted_second_pool_caller_is_caught():
    files = tree_files()
    files["kernel/duneos_kernel/src/vfs_dev.c"] += "\nstatic void *x(void) { return chunk_pool_alloc(0); }\n"
    assert pool_caller_problems(files) == ["kernel/duneos_kernel/src/vfs_dev.c"]
    files = tree_files()
    files["kernel/duneos_kernel/src/supervisor.c"] += "\nint y = hal_heap_map_pool(0, 0);\n"
    assert pool_caller_problems(files) == ["kernel/duneos_kernel/src/supervisor.c"]


def test_the_tmpfs_store_header_reaches_the_pool_only_through_its_ops():
    assert not re.search(r"\bchunk_pool_\w+|\bhal_heap_map_\w+", code(blob(STORE_H)))


def test_no_private_capability_bit_is_defined():
    files = {p: blob(p) for p in (HAL_C, POLICY_H, HAL_H, POOL_H, VFS_TMP_C)}
    assert private_capability_problems(files) == []


def test_a_planted_private_capability_bit_is_caught():
    files = {HAL_C: blob(HAL_C) + "\n#define CAP_CHUNK (1u << 28)\n"}
    assert private_capability_problems(files) == [HAL_C]
    files = {HAL_C: blob(HAL_C) + "\n#define MALLOC_CAP_CHUNK 0x10000000\n"}
    assert private_capability_problems(files) == [HAL_C]


def test_the_32k_region_is_in_the_heaps_table_without_exec_or_retention():
    assert table_problems(blob(TABLE_H)) == []


def test_a_planted_fault_in_the_heaps_table_is_caught():
    text = blob(TABLE_H)
    assert table_problems(text.replace("{ { S3_ANY | DHEAP_DMA | DHEAP_SIMD, 0, 0 } }",
                                       "{ { S3_ANY | DHEAP_DMA | S3_CODE, 0, 0 } }")) \
        == ["the bank is given for code or for the sleep hardware"]
    assert table_problems(text.replace("HEAP_MAP_BANK_FIRST(S3_DCACHE_KB, S3_PSRAM)", "1")) \
        == ["the bank is not first under HEAP_MAP_BANK_FIRST"]
    assert table_problems(text + "\n#define X 0x3C000000u\n") == ["the data-cache window is in the heap's table"]


def test_the_16k_region_is_never_given_to_the_allocator():
    src = code(blob(HAL_C), strings=False)
    assert "POOL16_LOW" in src
    assert "heap_caps_add_region" not in src and "SOC_RESERVE_MEMORY_REGION" not in src


def test_the_boot_checks_the_regions_first():
    body = code(blob(BOOT_C))
    start = body.index("void duneos_boot_run(void)")
    first = body[start:].split("{", 1)[1].strip()
    assert first.startswith("hal_heap_map_init();")
    assert "duneos_meminfo_mark(0)" in body[start:]
    assert body.index("hal_heap_map_init();") < body.index("duneos_meminfo_mark(0)")


def test_the_empty_implementation_names_no_esp_idf_header():
    text = blob(HAL_C)
    empty = text.split("#else", 1)[1]
    assert "#include" not in code(empty)


def test_every_arch_that_builds_the_hal_lists_the_file():
    assert "hal/hal_heap_map.c" in blob("arch/xtensa_esp32s3/arch.cmake")
    assert "hal_heap_map.c" in blob("arch/riscv32/arch.cmake")


def test_the_boot_line_and_the_failure_line_are_the_two_the_spec_names():
    src = blob(HAL_C)
    assert "heap map check failed: %s" in src
    assert "heap map: " in src
