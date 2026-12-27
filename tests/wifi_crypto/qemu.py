"""The S3 half of run.py: the image on DuneOS's scheduler, built with the parts of tools/dbt/toolchain/_esp_image.py."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

import run as base
import run_qemu
from dbt.toolchain import _esp_image as image

HERE, ROOT = base.HERE, base.ROOT


def build(idf, out):
    c = idf / "components"
    base.prepare(out, 0, False)
    (out / "hal").mkdir()
    shutil.copy(ROOT / "arch/xtensa_esp32s3/hal/hal_crypto.c", out / "hal")   # away from the real ll_idf.h beside it
    _, tc, qemu = run_qemu.tools()
    # The chip's own headers before the PC's stubs of them.
    chip = [HERE / "s3", c / "esp_hal_security/esp32s3/include", c / "esp_hal_security/include", c / "soc/esp32s3/include",
            c / "soc/esp32s3/register", c / "soc/include", c / "esp_rom/include", c / "esp_rom/esp32s3/include",
            c / "esp_rom/esp32s3/include/esp32s3", c / "esp_rom/esp32s3", c / "xtensa/include", c / "xtensa/esp32s3/include"]
    ours = [ROOT / d for d in image.INCLUDES if d != "tests/board/rp2350/shim"]
    flags = ["-Os", "-g3", "-std=gnu17", "-ffunction-sections", "-fdata-sections", "-fno-common", "-mlongcalls",
             "-mtext-section-literals", "-DIMAGE_ON_QEMU", *(f"-I{d}" for d in chip + ours)]
    hostap = [*(f"-D{d}" for d in base.DEFINES), *base.includes(idf, out), "-w"]
    own = [*(f"-D{d}" for d in base.DEFINES), *base.includes(idf, out), "-Wall", "-Wno-unused-function"]
    units = [(s, hostap) for s in base.sources(idf)] + [(s, [*hostap, *x]) for s, x in base.reference(idf)]
    units += [(ROOT / base.OWN / f, own) for f in ("crypto_hash.c", "crypto_aes.c")]
    units += [(ROOT / base.OWN / "crypto_p256.c", [*own, "-O2", *base.FAST]), (out / "hal/hal_crypto.c", own)]
    units += [(HERE / f, own) for f in ("test_main.c", "ref.c", "s3/s3_main.c")]
    units += [(ROOT / "lib/sha256/sha256.c", own), (c / "soc/dport_access_common.c", ["-w"])]
    shim = [f"-I{ROOT / 'tests/board/rp2350/shim'}", "-ffreestanding", "-fno-tree-loop-distribute-patterns"]
    units += [(ROOT / s, shim) for s in [*image.COMMON, *image.CORE, "kernel/duneos_kernel/src/osal_dsched.c",
                                         f"{image.BOARD}/libc_shim.c"]]
    objects = base.compile_all(tc["cc"], flags, units, out)
    elf = out / "image.elf"
    cmd = [tc["cc"], "-nostdlib", "-static", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments",
           "-Wl,--allow-multiple-definition",  # libc_shim.c's stdio and what newlib brings of its own
           f"-Wl,-T,{ROOT / image.BOARD / 'image.ld'}", f"-Wl,-T,{c / 'soc/esp32s3/ld/esp32s3.peripherals.ld'}",
           *objects, "-lc", "-lgcc", "-o", elf]
    subprocess.run([str(a) for a in cmd], check=True)
    return qemu, elf


def run(idf, out):
    qemu, elf = build(idf, out)
    run_qemu.VERDICT["crypto"] = r"crypto (PASSED|FAILED)"
    rc, text = run_qemu.run(qemu, elf, "crypto", 1200)
    sys.stdout.write(text)
    print(f"crypto on the emulated ESP32-S3: exit {rc}")
    return rc
