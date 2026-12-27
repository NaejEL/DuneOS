"""The heap of the Espressif boards is lib/heap: ESP-IDF's component of the same name gives headers, no code."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
CMAKE = "platform/esp_idf/heap/CMakeLists.txt"


def blob(path):
    ls = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "-s", "--", path], capture_output=True, text=True, check=True)
    return subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "blob", ls.stdout.split()[1]],
                          capture_output=True, text=True, check=True).stdout


def sources(cmake):
    return re.findall(r'"([^"]+\.[cS])"', re.search(r"SRCS(.*?)INCLUDE_DIRS", cmake, re.S).group(1))


def test_no_source_of_esp_idfs_heap_is_compiled():
    found = sources(blob(CMAKE))
    assert "${ROOT}/lib/heap/dheap.c" in found
    assert [s for s in found if "IDF" in s or "components/" in s] == []
    planted = blob(CMAKE).replace('"heap_caps.c"', '"$ENV{IDF_PATH}/components/heap/heap_caps.c"')
    assert [s for s in sources(planted) if "IDF" in s]


def test_the_start_of_the_heap_cannot_be_left_out_of_an_image():
    """Nothing calls init_heap(): once the only other function of its file moved, the M5Stack Core started without a heap."""
    assert re.search(r"^\s*WHOLE_ARCHIVE\s*$", blob(CMAKE), re.M)
    assert re.search(r"ESP_SYSTEM_INIT_FN\(init_heap, CORE,", blob("platform/esp_idf/heap/heap_start.c"))


def test_the_allocator_and_its_regions_name_no_sdk_and_no_scheduler():
    for path in ("lib/heap/dheap.c", "lib/heap/dheap_plan.c", "lib/heap/dheap_regions.c", "lib/heap/dheap_port.h",
                 "lib/heap/include/duneos/dheap.h", "lib/heap/include/duneos/dheap_regions.h"):
        includes = re.findall(r'#include\s+[<"]([^>"]+)[>"]', blob(path))
        assert not [i for i in includes if re.match(r"(esp_|freertos|soc/|sdkconfig|duneos/osal)", i)], path
