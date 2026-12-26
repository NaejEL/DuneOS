"""ADR 067: the seams of deep sleep and wake locks that no compiler checks.

Reads the git index (LEG-38), never the working tree or a generated file.
"""

import re
import subprocess
from pathlib import Path

import pytest
import yaml

from dbt import shell
from dbt.tests.profile_index import tracked_profile

REPO_ROOT = Path(__file__).resolve().parents[3]

HAL_HEADER = "kernel/duneos_kernel/include/duneos/hal_sleep.h"
HAL_IMPL = "arch/xtensa_esp32s3/hal/hal_sleep.c"
POWER_DIR = "kernel/duneos_kernel/src/power/"
SDK_SLEEP_INCLUDES = re.compile(
    r'#\s*include\s*[<"](esp_sleep|driver/rtc_io|esp_system|soc/\w+|esp_\w+)\.h[>"]')


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def test_the_sleep_hal_header_names_no_sdk_identifier():
    assert "esp_" not in blob(HAL_HEADER)
    assert "ESP_" not in blob(HAL_HEADER)


def test_the_sleep_hal_is_the_one_file_that_includes_the_sdk_sleep_api():
    assert "esp_sleep.h" in blob(HAL_IMPL)
    assert "hal/rtc_io_ll.h" in blob(HAL_IMPL)
    assert not re.search(r'#\s*include\s*[<"]driver/', blob(HAL_IMPL))
    arch = blob("arch/xtensa_esp32s3/arch.cmake")
    assert "hal/hal_sleep.c" in arch


def test_no_power_source_reaches_an_sdk_header():
    sources = [p for p in git("ls-files", "--", POWER_DIR).split() if p.endswith((".c", ".h"))]
    assert sources, "src/power/ lists no source"
    for path in sources:
        assert not SDK_SLEEP_INCLUDES.search(blob(path)), path
    for path in ("kernel/duneos_kernel/include/duneos/pm.h",
                 "kernel/duneos_kernel/include/duneos/pm_lock.h",
                 "kernel/duneos_kernel/include/duneos/pm_suspend.h",
                 "kernel/duneos_kernel/include/duneos/pm_ioctl.h"):
        assert not SDK_SLEEP_INCLUDES.search(blob(path)), path


def test_the_power_node_adds_no_export():
    symbols = blob("kernel/duneos_kernel/src/symbols.c")
    assert not re.search(r'SYM(?:_P)?\(\s*"(?:duneos_)?(?:pm_|power|suspend)', symbols)
    api = blob("kernel/duneos_kernel/include/duneos/api.h")
    assert "duneos_pm_" not in api and "suspend" not in api


def test_the_permission_bit_is_the_same_in_the_header_and_the_dbt_map():
    abi = blob("kernel/duneos_kernel/include/duneos/abi.h")
    match = re.search(r"#define\s+DUNEOS_PERM_POWER\s+\(1u\s*<<\s*(\d+)\)", abi)
    assert match, "abi.h has no DUNEOS_PERM_POWER"
    bit = int(match.group(1))
    assert bit == 15
    import sys
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    from dbt import capability_map
    assert capability_map.PERM_NAMES[1 << bit] == "DUNEOS_PERM_POWER"
    assert 1 << bit in capability_map.PERM_TO_CONFIG


@pytest.mark.parametrize("path,needed", [
    ("apps/system/bin/power/duneos.yaml", 32768 | 32),
    ("apps/user/settings/duneos.yaml", 32768),
])
def test_the_apps_that_open_the_power_node_declare_the_bit(path, needed):
    manifest = yaml.safe_load(blob(path))
    assert manifest["permissions"] & needed == needed


@pytest.mark.parametrize("profile", [
    "cardputer-default", "cardputer-full", "cardputer-release",
    "t-embed-default", "t-embed-full", "t-embed-release",
])
def test_the_bench_board_profiles_carry_the_power_command(profile):
    assert "power" in tracked_profile(profile)["apps_flash"]


@pytest.mark.parametrize("profile", ["m5stack-core-default", "guition-jc4880p443c-default"])
def test_a_board_with_no_wake_button_does_not_carry_the_power_command(profile):
    apps = tracked_profile(profile)["apps_flash"]
    assert "power" not in apps and "ps" in apps


def test_a_refused_sleep_leaves_the_wake_key_to_its_driver():
    """duneos_hal_gpio_set_dir() clears a pin's interrupt: on a board whose wake key is a kernel
    button (ADR 069) the suspend path may read the pin, never configure it."""
    pm = blob("kernel/duneos_kernel/src/power/pm.c")
    init = pm[pm.index("void duneos_pm_init(void)"):pm.index("int duneos_pm_open(")]
    rest = pm.replace(init, "")
    assert "duneos_hal_gpio_set_dir(DUNEOS_POWER_WAKE_PIN" in init
    assert "duneos_hal_gpio_get_level(DUNEOS_POWER_WAKE_PIN)" in rest
    assert not re.search(r"duneos_hal_gpio_(?:set_\w+|release)\(", rest)


# --- the RAM run: every program of the release image beside WiFi -----------------

RAM_SCRIPT = "tests/board/pwr-03-ram.yaml"


def _script_text(steps) -> str:
    out = []
    for step in steps:
        out.append(step.get("command", ""))
        out += [rx.pattern for rx in step.get("expect", [])]
    return "\n".join(out).replace(r"\b", " ")


def test_the_ram_script_starts_every_program_of_the_release_image(tmp_path):
    copy = tmp_path / "pwr-03-ram.yaml"
    copy.write_text(blob(RAM_SCRIPT), encoding="utf-8")
    text = _script_text(shell.parse_script(copy))
    # usb_shell is the console the script talks to.
    apps = set(tracked_profile("cardputer-release")["apps_flash"]) - {"usb_shell"}
    missing = [a for a in sorted(apps)
               if not re.search(rf"(?<![\w.-]){re.escape(a)}(?![\w-])", text)]
    assert len(apps) > 40 and missing == []


def test_the_ram_script_names_no_network_and_never_sleeps():
    text = blob(RAM_SCRIPT)
    assert not re.search(r"(?i)\b(ssid|psk|passphrase)\b|(?:[0-9a-f]{2}:){5}[0-9a-f]{2}", text)
    commands = re.findall(r"^    command: (.+)$", text, re.M)
    assert "power status" in commands
    assert not [c for c in commands if re.search(r"\bpower (?:sleep|hold)\b", c)]
    # Commands whose output holds an address or a network name run with it thrown away.
    assert not [c for c in commands
                if re.match(r"(?:ifconfig|iw|dmesg|route)\b", c) and "> /dev/null" not in c]


def test_the_device_table_has_room_for_the_power_node():
    header = blob("kernel/duneos_kernel/include/duneos/dev_driver.h")
    assert int(re.search(r"DUNEOS_DEV_MAX_DRIVERS\s+(\d+)", header).group(1)) >= 20


LIGHT_SLEEP_USE = re.compile(
    r"\b(?:esp_light_sleep_start|esp_pm_configure|esp_pm_lock_\w+)\b|"
    r"CONFIG_(?:PM_ENABLE|FREERTOS_USE_TICKLESS_IDLE)\s*=\s*y")


def test_light_sleep_cpu_retention_stays_out_of_the_image_while_nothing_light_sleeps():
    """The 2 KiB of retention and DMA-link code is dead weight only while no light sleep
    can start; the option is argued in sdkconfig.defaults, this pins its premise."""
    assert re.search(r"^CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=n$",
                     blob("sdkconfig.defaults"), re.M)
    tracked = git("ls-files", "--", "kernel", "arch", "platform", "boards", "sdkconfig.defaults",
                  "tools/duneos-bspgen.py", "tools/dbt/bspgen.py").split()
    # boards/*/sdkconfig.board is generated and gitignored: never read it (LEG-38).
    offenders = [p for p in tracked
                 if p.endswith((".c", ".h", ".defaults", ".yaml", ".py", ".cmake"))
                 and p not in MEASUREMENT_ONLY_TRIAL
                 and LIGHT_SLEEP_USE.search(blob(p))]
    assert offenders == []


# The 240 MHz dynamic-frequency trial lights the power manager on purpose and is compiled only
# under CONFIG_DUNEOS_DIAG_CPU_DFS, which no profile sets.
MEASUREMENT_ONLY_TRIAL = {"kernel/duneos_kernel/src/diag/cpu_trial.c"}


def test_the_dynamic_frequency_trial_is_compiled_only_by_its_own_option():
    sources = blob("kernel/duneos_kernel/sources.cmake")
    assert re.search(r'if\(CONFIG_DUNEOS_DIAG_CPU_DFS\)\s*list\(APPEND DUNEOS_KERNEL_SRCS "src/diag/cpu_trial\.c"\)',
                     sources)
    assert sources.count("cpu_trial.c") == 1
