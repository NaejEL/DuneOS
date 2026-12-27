#!/usr/bin/env python3
"""The WiFi supplicant's cryptography, checked with hostap's own files from the installed ESP-IDF.

    python3 run.py host      known answers on the PC, with a model of the engines (address and undefined sanitizers)
    python3 run.py host32    the same with the software SHA and the 16-bit arithmetic of the plain ESP32
    python3 run.py eloop     the event loop, with the PC's threads (address, then thread sanitizer)
    python3 run.py efuse     the eFuse reads of each chip, over a page that cannot be written
    python3 run.py ct        constant time, with clang's MemorySanitizer
    python3 run.py count     constant time again, in the instructions of the kernel's compilers on an emulated core
    python3 run.py qemu      known answers, two cores and task deletions on the emulated ESP32-S3

Exit status: 0 passed, 1 failed, 70 when a tool is missing.
"""
import hashlib
import hmac
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/qemu/esp32s3")]

from dbt.toolchain import esp_idf  # noqa: E402

OWN = "platform/esp_idf/wpa_supplicant"
HOSTAP = """common/sae common/sae_pk common/dragonfly common/ieee802_11_common common/wpa_common utils/common utils/wpabuf
utils/base64 crypto/sha1 crypto/sha256 crypto/sha1-prf crypto/sha256-prf crypto/sha256-kdf crypto/aes-cbc crypto/aes-ctr
crypto/aes-ccm crypto/aes-gcm crypto/aes-omac1 crypto/aes-siv crypto/aes-wrap crypto/aes-unwrap crypto/rc4
crypto/dh_groups crypto/sha1-internal crypto/aes-internal""".split()
DEFINES = """ESP_PLATFORM __ets__ ESP_SUPPLICANT ESPRESSIF_USE IEEE8021X_EAPOL USE_WPA2_TASK CONFIG_ECC CONFIG_IEEE80211W
CONFIG_SHA256 CONFIG_NO_RADIUS CONFIG_WPA3_SAE CONFIG_SAE_H2E CONFIG_SAE_PK CONFIG_SAE CONFIG_WPA3_COMPAT CONFIG_GMAC
CONFIG_OWE_STA""".split()
FAST = ["-DMUL64_IS_CONSTANT_TIME", "-DP256M_USE_UINT64_ADDSUB="]


def ptk_sha256():
    """802.11-2020, 12.7.1.7.2, over the inputs of the pairwise key derivation example."""
    pmk = bytes.fromhex("0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af")
    spa, aa = bytes.fromhex("b0b1b2b3b4b5"), bytes.fromhex("a0a1a1a3a4a5")
    nonces = sorted([bytes.fromhex("c0c1c2c3c4c5c6c7c8c9d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5"),
                     bytes.fromhex("e0e1e2e3e4e5e6e7e8e9f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405")])
    data, bits = b"".join(sorted([spa, aa])) + b"".join(nonces), 384
    out = b"".join(hmac.new(pmk, i.to_bytes(2, "little") + b"Pairwise key expansion" + data + bits.to_bytes(2, "little"),
                            hashlib.sha256).digest() for i in (1, 2))
    return out[:bits // 8].hex()


def sources(idf):
    src = idf / "components/wpa_supplicant/src"
    return [src / f"{f}.c" for f in HOSTAP]


def includes(idf, out, stub=True):
    w = idf / "components/wpa_supplicant"
    dirs = [out] + ([HERE / "stub"] if stub else []) + [HERE, w / "include", w / "port/include", w / "src", w / "src/utils",
            w / "src/common", w / "src/crypto", w / "esp_supplicant/src", ROOT / "kernel/duneos_kernel/include",
            ROOT / "third_party/p256-m", ROOT / "lib/sha256/include", idf / "components/esp_wifi/include",
            idf / "components/esp_event/include", idf / "components/esp_common/include"]
    return [f"-I{d}" for d in dirs]


def prepare(out, rounds, wycheproof):
    (out / "ptk_sha256.h").write_text(f'#define PTK_SHA256 "{ptk_sha256()}"\n')
    subprocess.run([sys.executable, HERE / "gen_vectors.py", out / "cases.h", str(rounds),
                    *([HERE / "wycheproof.txt"] if wycheproof else [])], check=True)


def compile_all(cc, flags, units, out):
    """units: (source, extra flags). Returns the objects."""
    objects, running = [], []
    for i, (source, extra) in enumerate(units):
        obj = out / f"{i}-{Path(source).stem}.o"
        objects.append(obj)
        running.append(subprocess.Popen([str(a) for a in [cc, *flags, *extra, "-c", source, "-o", obj]]))
        if len(running) >= (os.cpu_count() or 2):
            running.pop(0).wait() and sys.exit(1)
    if any([p.wait() for p in running]):
        sys.exit(1)
    return objects


def reference(idf):
    """hostap's software AES under other names."""
    names = [f"aes_{d}{s}" for d in ("encrypt", "decrypt") for s in ("", "_init", "_deinit")]
    rename = [f"-D{n}=ref_{n}" for n in names]
    crypto = idf / "components/wpa_supplicant/src/crypto"
    return [(crypto / f"aes-internal-{d}.c", [*rename, "-w"]) for d in ("enc", "dec")]


def host(idf, out, esp32):
    prepare(out, 40, True)
    shutil.copy(ROOT / "arch/xtensa_esp32s3/hal/hal_crypto.c", out)  # away from the real ll_idf.h beside it
    flags = ["-g", "-O1", "-std=gnu17", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-ffunction-sections",
             *(f"-D{d}" for d in DEFINES), *includes(idf, out)]
    own = [ROOT / OWN / "crypto_hash.c", ROOT / OWN / "crypto_aes.c", ROOT / OWN / "crypto_p256.c",
           out / "hal_crypto.c"]
    extra = ["-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-sign-compare",
             *([] if esp32 else FAST)]
    if esp32:
        own.append(ROOT / OWN / "sha_soft.c")
        extra.append("-DMODEL_ESP32")
    units = [(s, ["-w"]) for s in sources(idf)] + reference(idf) + [(s, extra) for s in own]
    units += [(HERE / f, ["-Wall", "-Wextra", "-Wno-unused-parameter", *(["-DMODEL_ESP32"] if esp32 else [])])
              for f in ("test_main.c", "host_main.c", "engine_model.c", "ref.c")]
    units += [(ROOT / "lib/sha256/sha256.c", []), (ROOT / "kernel/duneos_kernel/src/osal_pthread.c", ["-w", "-UESP_PLATFORM"])]
    exe = out / "test"
    objects = compile_all("gcc", flags, units, out)
    subprocess.run([str(a) for a in ["gcc", "-fsanitize=address,undefined", "-Wl,--wrap=free,--gc-sections", *objects, "-o", exe, "-lpthread"]],
                   check=True)
    return subprocess.run([exe], env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1"}).returncode


def constant_time(idf, out):
    if not shutil.which("clang"):
        print("clang is missing", file=sys.stderr)
        return 70
    (out / "ptk_sha256.h").write_text("")
    for name, mode in (("64-bit products", FAST), ("16-bit products", [])):
        # -O0 keeps every branch of the source, where an optimiser may turn one into a selection.
        flags = ["-g", "-O0", "-std=gnu17", "-w", "-fsanitize=memory", "-fno-sanitize-memory-param-retval",
                 "-ffunction-sections", "-DCT_MEMSAN", *(f"-D{d}" for d in DEFINES),
                 *includes(idf, out)]
        units = [(ROOT / OWN / "crypto_p256.c", mode), (HERE / "ct_main.c", []),
                 (idf / "components/wpa_supplicant/src/utils/wpabuf.c", [])]
        exe = out / "ct"
        subprocess.run([str(a) for a in ["clang", "-fsanitize=memory", "-Wl,--gc-sections", *compile_all("clang", flags, units, out), "-o", exe]],
                       check=True)
        print(f"{name}: ", end="", flush=True)
        if subprocess.run([exe]).returncode:
            return 1
        if subprocess.run([exe, "leak"], stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL).returncode == 0:
            print("the detector let a branch on a secret through")
            return 1
    return 0


def eloop(idf, out):
    for sanitizer in ("address,undefined", "thread"):
        flags = ["-g", "-O1", "-std=gnu17", f"-fsanitize={sanitizer}", *(f"-D{d}" for d in DEFINES), *includes(idf, out)]
        units = [(ROOT / OWN / "eloop.c", ["-Wall", "-Wextra", "-Wno-unused-parameter"]), (HERE / "eloop_main.c", ["-Wall"]),
                 (ROOT / "kernel/duneos_kernel/src/osal_pthread.c", ["-w", "-UESP_PLATFORM"])]
        exe = out / "eloop"
        subprocess.run([str(a) for a in ["gcc", f"-fsanitize={sanitizer}", *compile_all("gcc", flags, units, out), "-o", exe,
                                         "-lpthread"]], check=True)
        if subprocess.run([exe]).returncode:
            return 1
    return 0


def efuse(idf, out):
    c = idf / "components"
    for chip in ("esp32", "esp32s3", "esp32c3", "esp32p4"):
        dirs = [HERE / "stub_efuse", c / "efuse/include", c / f"efuse/{chip}/include", c / f"esp_hal_security/{chip}/include",
                c / "esp_hal_security/include", c / f"soc/{chip}/include", c / f"soc/{chip}/register", c / "soc/include",
                c / "esp_common/include", c / "esp_hw_support/include", c / f"hal/{chip}/include", c / "hal/platform_port/include", c / "hal/include",
                c / "esp_rom/include", c / f"esp_rom/{chip}/include", c / f"esp_rom/{chip}/include/{chip}"]
        dirs += [c / f"soc/{chip}/register/hw_ver3"] if chip == "esp32p4" else []
        flags = ["-g", "-O1", "-std=gnu17", "-w", "-fno-pie", f"-DCONFIG_IDF_TARGET_{chip.upper()}=1", *(f"-I{d}" for d in dirs)]
        exe = out / "efuse"
        units = [(ROOT / "arch/xtensa_esp32s3/hal/hal_efuse.c", []), (HERE / "efuse_main.c", ["-include", "soc/efuse_reg.h"]),
                 (c / f"efuse/{chip}/esp_efuse_table.c", [])]
        base = re.search(r"\bEFUSE\s*=\s*(0x[0-9A-Fa-f]+)", (c / f"soc/{chip}/ld/{chip}.peripherals.ld").read_text())
        subprocess.run([str(a) for a in ["gcc", "-no-pie", *([f"-Wl,--defsym,EFUSE={base[1]}"] if base else []),
                                         *compile_all("gcc", flags, units, out), "-o", exe]], check=True)
        print(f"{chip}: ", end="", flush=True)
        if subprocess.run([exe]).returncode:
            return 1
    return 0


def main():
    modes = ("host", "host32", "eloop", "efuse", "ct", "count", "qemu")
    if len(sys.argv) != 2 or sys.argv[1] not in modes:
        print(__doc__)
        return 2
    idf = esp_idf.find_toolchain_root()
    if idf is None:
        print("ESP-IDF is missing (dbt setup)", file=sys.stderr)
        return 70
    idf = Path(idf)
    with tempfile.TemporaryDirectory(prefix="wifi-crypto-", dir=os.environ.get("TMPDIR")) as tmp:
        out, mode = Path(tmp), sys.argv[1]
        if mode == "eloop":
            return eloop(idf, out)
        if mode == "efuse":
            return efuse(idf, out)
        if mode == "ct":
            return constant_time(idf, out)
        if mode in ("qemu", "count"):
            import qemu
            return (qemu.run if mode == "qemu" else qemu.count)(idf, out)
        return host(idf, out, mode == "host32")


if __name__ == "__main__":
    sys.exit(main())
