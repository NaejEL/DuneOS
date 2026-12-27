"""HAL-LL-01 AC8 — the thin layer pins the ESP-IDF version, and every LL file goes through it.

Reads the git index (LEG-38). The `#error` is what turns an ESP-IDF bump into a build error
that says what to re-read, instead of a wrong register write.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
THIN_LAYER = "arch/xtensa_esp32s3/hal/ll_idf.h"
# ll_pad.h is the pad half of the thin layer: only ll_idf.h includes it (test_the_pad_half_is_reached_only_through_the_thin_layer).
THIN_LAYER_PART = "arch/xtensa_esp32s3/hal/ll_pad.h"
LL_INCLUDE = re.compile(r'#\s*include\s*[<"]hal/\w+_ll\.h[>"]')
USES_THIN_LAYER = re.compile(r'#\s*include\s*"(?:[\w.]+/)*ll_idf\.h"')

# The LL calls that write a register ESP-IDF's struct declares without `volatile`, or reach it by memcpy.
PLAIN_REGISTER = re.compile(r"\b(?:emac_ll_(?:set_addr|set_[rt]x_desc_addr|(?:receive|transmit)_poll_demand)"
                            r"|sdmmc_ll_set_command)\(")


def git(*args: str) -> bytes:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True).stdout


def blobs_under(prefix: str) -> dict[str, str]:
    out = {}
    for line in git("ls-files", "-s", "--", prefix).decode().splitlines():
        meta, _, path = line.partition("\t")
        mode, sha, _stage = meta.split()
        if mode != "160000" and path.endswith((".c", ".h")):
            out[path] = git("cat-file", "blob", sha).decode(errors="replace")
    return out


def files_without_the_layer(files: dict[str, str]) -> list[str]:
    return sorted(p for p, t in files.items()
                  if p not in (THIN_LAYER, THIN_LAYER_PART) and LL_INCLUDE.search(t) and not USES_THIN_LAYER.search(t))


def test_a_file_with_an_ll_include_and_no_thin_layer_is_named():
    files = {"arch/x/hal/a.c": '#include "hal/ledc_ll.h"\n',
             "arch/x/hal/b.c": '#include "hal/ledc_ll.h"\n#include "ll_idf.h"\n',
             "arch/y/hal/b.c": '#include "hal/ledc_ll.h"\n#include "../../x/hal/ll_idf.h"\n',
             "arch/x/hal/c.c": '#include "driver/ledc.h"\n'}
    assert files_without_the_layer(files) == ["arch/x/hal/a.c"]


def test_the_thin_layer_refuses_any_esp_idf_version_but_the_pinned_one():
    text = git("show", f":{THIN_LAYER}").decode()
    guard = re.search(r"#if\s+ESP_IDF_VERSION\s*!=\s*ESP_IDF_VERSION_VAL\((\d+),\s*(\d+),\s*(\d+)\)"
                      r"\s*\n#error\s+\"([^\"]+)\"\s*\n#endif", text)
    assert guard, f"{THIN_LAYER} has no version guard ending in an #error"
    assert "re-read" in guard.group(4)
    pinned = ".".join(guard.group(i) for i in (1, 2, 3))

    manifest = yaml.safe_load(git("show", ":third_party/DEPENDENCIES.yaml").decode())
    sdk = next(e for e in manifest["dependencies"] if e["name"] == "esp-idf")
    assert f"v{pinned}" == str(sdk["version"]), "the guard and third_party/DEPENDENCIES.yaml pin different versions"


def test_every_arch_file_that_includes_an_ll_header_includes_the_thin_layer():
    assert files_without_the_layer(blobs_under("arch")) == []


def unordered_writes(files: dict[str, str]) -> list[str]:
    return sorted(f"{p}: {m[0]}" for p, t in files.items() for m in PLAIN_REGISTER.finditer(t)
                  if not t[:m.start()].endswith("LL_PLAIN_REG("))


def test_a_write_to_a_plain_register_is_fenced():
    call = "emac_ll_set_rx_desc_addr(&EMAC_DMA, a)"
    assert unordered_writes({"a.c": f"LL_PLAIN_REG({call});"}) == []
    assert unordered_writes({"a.c": f"{call};"}) == ["a.c: emac_ll_set_rx_desc_addr("]
    assert unordered_writes({"a.c": "sdmmc_ll_set_command(hw, c);"}) == ["a.c: sdmmc_ll_set_command("]
    assert unordered_writes({"a.c": "sdmmc_ll_set_command_arg(hw, 0);"}) == []
    assert unordered_writes(blobs_under("arch")) == []


def test_the_pad_half_is_reached_only_through_the_thin_layer():
    files = blobs_under("arch")
    assert re.search(r'#\s*include\s*"ll_pad\.h"', files[THIN_LAYER])
    including = sorted(p for p, t in files.items()
                       if p not in (THIN_LAYER, THIN_LAYER_PART) and re.search(r'#\s*include\s*"ll_pad\.h"', t))
    assert including == []
