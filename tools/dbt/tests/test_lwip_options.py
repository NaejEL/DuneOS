"""lwIP's configuration has one copy: lwipopts.h, and the kernel's Kconfig for what a board may change.

ADR 013 records why each option that DuneOS depends on is set; it names them and repeats no value.
Reads the git index (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

ADR_013 = "docs/adr/013-network-architecture.md"
OPTS = "kernel/duneos_kernel/include/duneos/backend/lwip/lwipopts.h"
KCONFIG = "kernel/duneos_kernel/Kconfig"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, text=True, check=True).stdout


def defined(text: str) -> dict[str, str]:
    code = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return {m[1]: m[2].strip() for m in re.finditer(r"^#define (\w+)(?:\([^)]*\))?[ \t]*(.*)$", code, re.M)}


def recorded() -> list[str]:
    section = _git("show", f":{ADR_013}").split("lwIP options record", 1)[1]
    table = section[section.index("| Option |"):].split("\n\n", 1)[0]
    return [name for row in table.splitlines()[2:] for name in re.findall(r"`(\w+)`", row.split("|")[1])]


def test_every_recorded_option_is_set_in_the_one_place():
    opts, names = defined(_git("show", f":{OPTS}")), recorded()
    assert len(names) >= 10
    assert [n for n in names if n not in opts] == []


def test_the_record_repeats_no_value():
    section = _git("show", f":{ADR_013}").split("lwIP options record", 1)[1]
    header = section[section.index("| Option |"):].splitlines()[0]
    assert [c.strip() for c in header.strip("|").split("|")] == ["Option", "Why"]


def test_a_board_value_is_a_symbol_of_the_kernels_kconfig():
    kconfig = _git("show", f":{KCONFIG}")
    used = set(re.findall(r"CONFIG_(DUNEOS_\w+)", _git("show", f":{OPTS}")))
    assert used and [s for s in sorted(used) if not re.search(rf"^config {s}$", kconfig, re.M)] == []


def test_no_file_sets_an_option_of_esp_idfs_lwip():
    files = ["sdkconfig.defaults",
             *_git("ls-files", "kconfig/*", "boards/*.yaml", "tests/board/net_tune/*.defaults").split()]
    assert len(files) > 10
    assert [f for f in files if re.search(r"\bCONFIG_LWIP_", _git("show", f":{f}"))] == []


def test_lwip_is_built_unpatched_from_one_list():
    cmake = _git("show", ":kernel/duneos_kernel/lwip.cmake")
    assert "third_party/lwip/src" in cmake
    for replaced in ("core/memp.c", "core/ipv4/acd.c"):
        assert f"${{_lwip}}/{replaced}" not in cmake, f"{replaced} is DuneOS's (src/drivers/net/)"
    assert "${DUNEOS_LWIP_SRCS}" in _git("show", ":platform/esp_idf/lwip/CMakeLists.txt")
