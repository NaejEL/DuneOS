"""The host tests of the SPI engine and of the SD card driver fail when the code is broken.

Each mutant is one line of the shipped source changed in a copy, compiled with the shipped test. A
mutant the test lets through is a rule nobody checks. Reads the git index (LEG-38).
"""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
ENGINE = "arch/xtensa_esp32s3/hal/ll_spi_xfer.h"
SPI = "kernel/duneos_kernel/src/drivers/storage/sd_spi.c"
CARD = "kernel/duneos_kernel/src/drivers/storage/sd_card.c"
FILES = [ENGINE, SPI, CARD,
         "kernel/duneos_kernel/include/duneos/sd_card.h",
         "kernel/duneos_kernel/include/duneos/sd_spi.h",
         "tests/host/tassert.h", "tests/host/sd_card_sim.h",
         "tests/host/test_sd_card.c", "tests/host/test_hal_ll_spi.c",
         "tests/host/fake_spi/hal/spi_ll.h", "tests/host/fake_spi/hal/gdma_ll.h",
         "tests/host/fake_spi/hal/dma_types.h", "tests/host/fake_spi/soc/soc_caps.h"]

MUTANTS = {
    "a misaligned receive goes to the DMA": (ENGINE, "size_t head = rx ? (4u - ((uintptr_t)rx & 3u)) & 3u : 0;",
                                             "size_t head = 0;"),
    "a receive of odd length goes to the DMA": (ENGINE, "if (rx) n &= ~(size_t)3u;\n                rc = ll_spi_run(s, tx, rx, n, true);",
                                                "rc = ll_spi_run(s, tx, rx, n, true);"),
    "the bounced bytes never reach the caller": (ENGINE, "if (rc == 0 && rx) memcpy(rx, b, n);", ""),
    "the DMA channel stays selected": (ENGINE, "    s->env->dma_select(s->ctx, false);\n", ""),
    "the DMA link stays started": (ENGINE, "        ll_spi_dma_disarm(s);\n        spi_ll_cpu_tx", "        spi_ll_cpu_tx"),
    "the DMA channel stays selected after a timeout": (ENGINE, "        ll_spi_dma_disarm(s);\n        s->env", "        s->env"),
    "the done flag of the last transfer is kept": (ENGINE, "    spi_ll_clear_int_stat(hw);\n", ""),
    "a timeout leaves the controller as it is": (ENGINE, "        s->env->periph_reset(s->ctx);\n", ""),
    "a late interrupt is a timeout": (ENGINE, "                return spi_ll_usr_is_done(s->hw) ? 0 : -ETIMEDOUT;",
                                      "                return -ETIMEDOUT;"),
    "the stop token goes to a busy card": (SPI, "        if ((rc = wait_ready(s, NULL)) != 0) return rc;\n        const",
                                           "        const"),
    "a cut command is forgotten": (SPI, "        s->cut = cut_by(c, rc);\n", ""),
    "no block for a card that waits for one": (SPI, "if (rc == -ENODEV && s->crc_on && s->cut != CUT_OTHER)", "if (0)"),
    "the CRC16 of a read is not checked": (SPI, "if (s->crc_on && duneos_sd_crc16(dst, c->blklen)", "if (0 && duneos_sd_crc16(dst, c->blklen)"),
    "a refused block is taken for accepted": (SPI, "case 5:  return -EILSEQ;", "case 5:  break;"),
    "a wait never sleeps": (SPI, "    if (waited >= spin_us) s->io->sleep_ms(s->io->ctx, 1);\n", "    (void)spin_us;\n"),
    "each wait for a stuck card is a long one": (SPI, "s->stuck ? STUCK_MS : DUNEOS_SD_SPI_WAIT_MS", "DUNEOS_SD_SPI_WAIT_MS"),
    "the status after a write is not read": (CARD, "if (err == 0 && !write) return 0;", "if (err == 0) return 0;"),
    "a failed command is not sent again": (CARD, "attempt == TRIES", "attempt == 1"),
    "a write-protected card is tried again": (CARD, "(status & ST_HOPELESS)", "0"),
    "an erase is rounded": (CARD, "if (rc == 0 && (lba % c->erase_unit || count % c->erase_unit)) rc = -EINVAL;", ""),
    "a reset card is taken for initialised": (CARD, "return r1 & R1_IDLE ? -ENODEV : rc;", "return rc;"),
}


def _tree(tmp_path: Path) -> Path:
    for name in FILES:
        out = tmp_path / name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{name}"],
                                      capture_output=True, text=True, check=True).stdout)
    return tmp_path


def _run(root: Path, engine: bool) -> bool:
    """True when the host test passes."""
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed: the host C suite is built with it"
    host = root / "tests/host"
    flags = ["-std=c17", "-O1", "-D_POSIX_C_SOURCE=200809L", f"-I{host}"]
    builds = []
    if engine:
        for chip in ("FAKE_S3", "FAKE_ESP32"):
            builds.append([*flags, f"-D{chip}", "-DLL_SPI_HOST_TEST", f"-I{host / 'fake_spi'}",
                           f"-I{(root / ENGINE).parent}", str(host / "test_hal_ll_spi.c")])
    else:
        builds.append([*flags, f"-I{root / 'kernel/duneos_kernel/include'}", str(host / "test_sd_card.c"),
                       str(root / CARD), str(root / SPI)])
    for i, args in enumerate(builds):
        exe = root / f"t{i}"
        subprocess.run([gcc, *args, "-o", str(exe)], check=True, capture_output=True, text=True)
        try:
            if subprocess.run([str(exe)], capture_output=True, timeout=120).returncode != 0:
                return False
        except subprocess.TimeoutExpired:
            return False
    return True


@pytest.mark.parametrize("engine", [True, False])
def test_the_shipped_source_passes(tmp_path, engine):
    assert _run(_tree(tmp_path), engine)


@pytest.mark.parametrize("name", MUTANTS)
def test_a_mutant_is_caught(tmp_path, name):
    path, old, new = MUTANTS[name]
    root = _tree(tmp_path)
    text = (root / path).read_text()
    assert text.count(old) == 1, "the mutant's line moved: update it"
    (root / path).write_text(text.replace(old, new))
    assert not _run(root, path == ENGINE), "the host test does not see this"
