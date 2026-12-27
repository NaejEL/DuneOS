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


def count(idf, out):
    """The instructions of crypto_p256.c and of hostap's SAE, compiled as in the kernel, for one secret and another; the
    files around them at each level board.yaml's `optimize` may give."""
    _, tc, qemu = run_qemu.tools()
    base.prepare(out, 0, False)
    esp32 = Path(tc["cc"]).with_name(Path(tc["cc"]).name.replace("esp32s3", "esp32"))
    src = idf / "components/wpa_supplicant/src"
    sae = [src / f"common/{f}.c" for f in ("sae", "dragonfly")]
    hostap = [src / f"{f}.c" for f in ("crypto/sha1", "crypto/sha1-internal", "crypto/sha256",
                                       "crypto/sha256-prf", "crypto/sha256-kdf", "crypto/dh_groups", "utils/wpabuf", "utils/common",
                                       "common/wpa_common", "common/ieee802_11_common")]
    for name, cc, fast, level in [("ESP32-S3", tc["cc"], base.FAST, o) for o in ("-Og", "-O2")] + \
                                 [("ESP32", esp32, [], o) for o in ("-Og", "-O2")]:
        flags = ["-std=gnu17", "-ffunction-sections", "-fdata-sections", "-mlongcalls", "-w",
                 *(f"-D{d}" for d in base.DEFINES), *base.includes(idf, out)]
        units = [(ROOT / base.OWN / "crypto_p256.c", ["-O2", *fast]), (HERE / "s3/bare_start.S", []),
                 (HERE / "s3/bare_count.c", ["-Os", "-fno-builtin"]), *((f, ["-Os"]) for f in sae),
                 *((f, [level]) for f in hostap),
                 (ROOT / base.OWN / "crypto_hash.c", [level]), (ROOT / base.OWN / "sha_soft.c", [level]),
                 (ROOT / "lib/sha256/sha256.c", [level])]
        elf = out / "count.elf"
        link = subprocess.run([str(a) for a in [cc, "-nostartfiles", "-static", "-Wl,--gc-sections",
                                                f"-Wl,-T,{HERE / 's3/bare.ld'}", *base.compile_all(cc, flags, units, out),
                                                "-o", elf]], capture_output=True, text=True)
        if link.returncode:  # else newlib's notes about system calls nothing here makes
            print(link.stderr)
            return 1
        print(f"code for the {name}, the rest of the kernel at {level}:", flush=True)
        # 32 ns of the emulator's clock for each instruction, more than one tick of the cycle counter.
        rc = subprocess.run([str(qemu), "-M", "esp32s3", "-semihosting", "-display", "none", "-monitor", "none", "-serial", "none",
                             "-icount", "shift=5,align=off,sleep=off", "-kernel", str(elf)],
                            stdin=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=1800).returncode
        if rc:
            print(f"exit {rc}")
            return 1
    return 0


def run(idf, out):
    qemu, elf = build(idf, out)
    run_qemu.VERDICT["crypto"] = r"crypto (PASSED|FAILED)"
    rc, text = run_qemu.run(qemu, elf, "crypto", 1200)
    sys.stdout.write(text)
    print(f"crypto on the emulated ESP32-S3: exit {rc}")
    return rc
