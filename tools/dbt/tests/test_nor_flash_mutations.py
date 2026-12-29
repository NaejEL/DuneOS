"""The flash driver's host tests see each of these faults. A fault here costs the owner's files or
the board, so the tests are tested: a mutant the suite lets through is a red test."""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
CHIP = "lib/norflash/include/duneos/nor_chip.h"
TABLE = "lib/norflash/nor_table.c"
HAL = "arch/xtensa_esp32s3/hal/hal_flash.c"

MUTANTS = {
    "the list of what may be written is not looked at": (CHIP, "|| !nor_may_write(w, addr, n))", ")"),
    "an erase does not look at the list": (CHIP, "|| !nor_may_write(w, addr, DUNEOS_NOR_SECTOR)) return", ") return"),
    "only the first byte is looked for in the list": (CHIP, " && n <= w->to[i] - addr) return true;", ") return true;"),
    "a program wraps inside its page": (CHIP, "|| addr % DUNEOS_NOR_PAGE + n > DUNEOS_NOR_PAGE ", ""),
    "an erase takes any address": (CHIP, "if (addr % DUNEOS_NOR_SECTOR || ", "if ("),
    "a protected chip is taken for written": (CHIP, " && !(st & NOR_ST_PROTECT)) return 0;", ") return 0;"),
    "a chip that ignores write-enable is taken for written": (CHIP, "if ((st & NOR_ST_ENABLED) && ", "if ("),
    "success is said before the chip is done": (CHIP, "if (sent && nor_wait(bus, step_us, limit_us) == 0) return 0;",
                                                "if (sent) return 0;"),
    "a lost command is a success": (CHIP, "if (sent && nor_wait(", "if (nor_wait("),
    "a chip that hangs is waited for without end": (CHIP, "if (waited >= limit_us) return -ETIMEDOUT;", ""),
    "a chip that hangs is not reset": (CHIP, "return nor_rescue(bus) == 0 ? -EIO : -ETIMEDOUT;", "return -EIO;"),
    "the table's sum is not checked": (TABLE, "if (t.count == 0 || memcmp(sum, e + 16, sizeof sum) != 0) return -EILSEQ;", ""),
    "a table without a sum is taken": (TABLE, "if (magic != MAGIC) return -EILSEQ;",
                                       "if (magic != MAGIC) { *out = t; return 0; }"),
    "partitions may lie on each other": (TABLE, "if (p->at < o->at + o->size && o->at < p->at + p->size) return false;", ""),
    "a partition may leave the chip": (TABLE, "|| p->size > chip_bytes - p->at) return false;", ") return false;"),
    "a partition may cover the table": (TABLE, "p->at < table_at + DUNEOS_NOR_SECTOR || ", ""),
    "the kernel's partition may be written": (TABLE, "p->type != TYPE_DATA || ", ""),
    "a read-only partition may be written": (TABLE, " || p->read_only) continue;", ") continue;"),
    "a write goes past its partition": (HAL, "    if (!inside(flash, off, n))\n        return -EINVAL;\n    int rc = write_at",
                                        "    int rc = write_at"),
    "a write forgets the lock": (HAL, "    ll_flash_saved_t saved;\n    ll_flash_stop();\n    ll_flash_save(&saved);\n    int rc = data",
                                "    ll_flash_saved_t saved;\n    ll_flash_save(&saved);\n    int rc = data"),
    "a dead chip is returned to": (HAL, "    if (rc == -ETIMEDOUT)\n        ll_flash_lost();\n", ""),
    "the caches keep what was there": (HAL, "        ll_flash_forget(f->map + (from - f->at), to - from);\n", ""),
    "far memory is read with the flash stopped": (HAL, "ll_flash_ram(p, c) ? chip_write(at, p, c) : write_copied(at, p, c)",
                                                  "chip_write(at, p, c)"),
    "a failed page is not said": (HAL, "        if (rc != 0)\n            return rc;\n        at += c, p += c, n -= c;",
                                  "        at += c, p += c, n -= c;"),
    "the window is read past its end": (HAL, "off < f->shown ? f->shown - off : 0;", "n;"),
    "every partition asks for the window": (HAL, "    if (given)\n        return 0;\n", ""),
    "a faster read is believed without a look": (HAL, "memcmp(again, table + off, sizeof again) != 0", "false"),
    "a command answers into far memory": (HAL, "bool direct = ll_flash_ram(to, c);", "bool direct = true;"),
    "a write outside the window empties the caches": (HAL, "if (!f->map || at >= f->at + SHOWN(f)",
                                                      "if (!f->map || at >= f->at + f->size"),
}


@pytest.fixture(scope="module")
def tree(tmp_path_factory):
    """The committed tree, not the working one."""
    root = tmp_path_factory.mktemp("nor")
    names = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "lib/norflash", "tests/host/fake_flash", HAL,
                            "tests/host/nor_sim.h", "tests/host/tassert.h", "tests/host/test_nor_chip.c",
                            "tests/host/test_hal_flash.c", "kernel/duneos_kernel/include",
                            "kernel/duneos_kernel/src/vfs", "kernel/duneos_kernel/src/osal_pthread.c"],
                           capture_output=True, text=True, check=True).stdout.split()
    for name in names:
        out = root / name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{name}"],
                                       capture_output=True, check=True).stdout)
    lfs = REPO_ROOT / "third_party/littlefs"
    if not (lfs / "lfs.c").exists():
        pytest.fail("third_party/littlefs is empty: clone with --recursive")
    for src in (REPO_ROOT / "kernel/duneos_kernel/src/vfs/lfs_stat_attr.c", lfs / "lfs_util.c"):
        subprocess.run([_gcc(), "-std=c17", "-O1", "-w", "-DLFS_NO_DEBUG", "-DLFS_NO_WARN", "-DLFS_NO_ERROR",
                        f"-I{lfs}", "-c", str(src), "-o", str(root / (src.stem + ".o"))], check=True)
    return root


def _gcc() -> str:
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed: the host C suite is built with it"
    return gcc


def _passes(root: Path) -> bool:
    host, kernel = root / "tests/host", root / "kernel/duneos_kernel"
    common = [_gcc(), "-std=c17", "-O1", "-w", "-D_POSIX_C_SOURCE=200809L", f"-I{root / 'lib/norflash/include'}", f"-I{host}"]
    builds = {
        "chip": [*common, str(host / "test_nor_chip.c"), str(root / TABLE)],
        "hal": [*common, "-D_DEFAULT_SOURCE", "-DLL_FLASH_HOST_TEST", "-pthread", f"-I{host / 'fake_flash'}",
                f"-I{kernel / 'include'}", f"-I{REPO_ROOT / 'third_party/littlefs'}", str(host / "test_hal_flash.c"),
                str(root / HAL), str(root / TABLE), str(kernel / "src/vfs/vfs_lfs.c"), str(root / "lfs_stat_attr.o"),
                str(root / "lfs_util.o"), str(kernel / "src/osal_pthread.c")],
    }
    builds["hal_esp32"] = [*builds["hal"], "-DFAKE_ROOM=6144"]
    builds["hal_esp32_quad_off"] = [*builds["hal"], "-DFAKE_ROOM=0"]
    for name, args in builds.items():
        exe = root / f"test_{name}"
        subprocess.run([*args, "-o", str(exe)], check=True, capture_output=True, text=True)
        try:
            if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode != 0:
                return False
        except subprocess.TimeoutExpired:
            return False
    return True


def test_the_shipped_source_passes(tree):
    assert _passes(tree)


@pytest.mark.parametrize("name", MUTANTS)
def test_a_mutant_is_caught(tree, name):
    path, old, new = MUTANTS[name]
    file = tree / path
    text = file.read_text()
    assert text.count(old) == 1, "the mutant's line moved: update it"
    file.write_text(text.replace(old, new))
    try:
        assert not _passes(tree), "the host tests do not see this"
    finally:
        file.write_text(text)
