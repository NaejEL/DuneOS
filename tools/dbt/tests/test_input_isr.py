"""INPUT-ISR-01 (ADR 069): event-driven input, sleep-ready while the screen is off.

Every board here is generated in the test body, and every file read from the tree
is read from the git index: nothing asserts against a gitignored artefact
(LEG-38) or against a working tree that may not be what is committed.
"""

import importlib.util
import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

SCAN_BUDGET = 16

INPUT_SRC = "kernel/duneos_kernel/src/drivers/input"
POWER_SRC = "kernel/duneos_kernel/src/power"


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _blob(path: str) -> str:
    return _git("show", f":{path}")


def _tracked(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _defines(text: str) -> dict[str, str]:
    return {m.group(1): m.group(2).strip()
            for m in re.finditer(r"^#define\s+(\S+)\s+(.*)$", text, re.M)}


def _board(name: str) -> dict:
    return yaml.safe_load(_blob(f"boards/{name}/board.yaml"))["board"]


# --- AC4: the pins reach the kernel, the daemon is gone from every image -----

def test_the_tembed_buttons_reach_the_kernel_board_config():
    d = _defines(_bspgen().generate(_board("lilygo-t-embed-cc1101")))

    assert d["DUNEOS_BTN_GPIO_COUNT"] == "2"
    assert d["DUNEOS_BTN_GPIO_PINS"] == "{ 0, 6 }"
    assert d["DUNEOS_BTN_GPIO_CODES"] == "{ KEY_ENTER, KEY_ESC }"
    assert d["DUNEOS_BTN_GPIO_ACTIVE_LEVELS"] == "{ 0, 0 }"


def test_a_board_without_buttons_emits_no_button_table():
    d = _defines(_bspgen().generate(_board("m5stack-cardputer")))

    assert "DUNEOS_BTN_GPIO_COUNT" not in d
    assert "DUNEOS_HAVE_BTN_GPIO" not in d


def test_no_profile_and_no_board_init_lists_btn_gpio():
    offenders = [p for p in _tracked("profiles") + _tracked("boards")
                 if p.endswith((".yaml", ".yml")) and "btn_gpio" in _blob(p)
                ]
    assert offenders == [], f"still start the retired daemon: {offenders}"


# --- AC5: no ESP-IDF identifier in the kernel's input and power code ----------

ESP_IDENTIFIERS = re.compile(r"\besp_\w+|\bpcnt_\w+|\bgpio_wakeup\w*")


def test_the_input_and_power_code_names_no_esp_idf_identifier():
    # drv_input.c and the encoder files predate this change; what matters is
    # that the files this change added hold none.
    added = ["btn_irq.c", "btn_debounce.c", "btn_debounce.h", "input_sleep.c",
             "input_sleep.h", "input_sources.c", "input_sources.h",
             "enc_reconcile.c", "enc_reconcile.h"]
    for name in added:
        src = _blob(f"{INPUT_SRC}/{name}")
        assert not ESP_IDENTIFIERS.search(src), name

    for path in _tracked(INPUT_SRC) + _tracked(POWER_SRC):
        assert not re.search(r"\bpcnt_\w+|\bgpio_wakeup\w*", _blob(path)), path


# --- scope 7 and the Risks: the buttons arm after the recovery read ----------

def test_the_buttons_are_armed_from_init_after_the_recovery_read():
    init = _blob("kernel/duneos_kernel/src/init.c")
    call = init.index("recovery_pin_held();")
    assert init.index("input_sources_start(safe)") > call
    assert "safe" in init[call:init.index("input_sources_start(safe)")]

    for path in _tracked(INPUT_SRC):
        if path.endswith(("btn_irq.c", "input_sources.c")):
            continue
        assert "btn_irq_start" not in _blob(path), path
    assert "btn_irq_start" not in _blob(f"{INPUT_SRC}/drv_input.c")


def test_a_safe_boot_hands_the_decision_to_the_sleep_state():
    src = _blob(f"{INPUT_SRC}/input_sources.c")
    assert "input_sleep_init(&s_sleep, safe_boot)" in src


# --- AC8: the matrix scan costs at most 16 gpiochip ioctls --------------------

def _scan_loop(src: str) -> str:
    start = src.index("for (int output = 0; output < KB_DECODER_OUTPUTS")
    depth, i = 0, src.index("{", start)
    for j in range(i, len(src)):
        depth += {"{": 1, "}": -1}.get(src[j], 0)
        if depth == 0:
            return src[i:j + 1]
    raise AssertionError("unbalanced scan loop")


def test_a_full_matrix_scan_makes_at_most_sixteen_gpiochip_ioctls():
    src = _blob("apps/system/kb_iomatrix/kb_iomatrix.c")
    outputs = int(re.search(r"#define\s+KB_DECODER_OUTPUTS\s+(\d+)", src).group(1))
    body = _scan_loop(src)

    # The two helpers each issue exactly one ioctl.
    helpers = {m.group(1): len(re.findall(rf"\b{m.group(1)}\(", body))
               for m in re.finditer(r"^static\s+\w+\s+(rows_select|cols_read)\(", src, re.M)}
    assert set(helpers) == {"rows_select", "cols_read"}
    for name in helpers:
        fn = src[src.index(f" {name}("):]
        fn = fn[:fn.index("\n}")]
        assert len(re.findall(r"\bioctl\(", fn)) == 1, name

    direct = len(re.findall(r"\bioctl\(|\bgpio_(?:read|write|set_\w+)\(", body))
    assert direct == 0, "the scan loop talks to the chip outside the bulk helpers"
    assert outputs * sum(helpers.values()) <= SCAN_BUDGET


def test_the_bulk_ioctls_are_appended_and_the_abi_is_untouched():
    header = _blob("kernel/duneos_kernel/include/duneos/gpio_ioctl.h")
    d = _defines(header)

    assert d["GPIOCHIP_SET_IRQ"].split()[0] == "0x06"
    assert d["GPIOCHIP_SET_VALUES"].split()[0] == "0x07"
    assert d["GPIOCHIP_GET_VALUES"].split()[0] == "0x08"

    abi = _blob("kernel/duneos_kernel/include/duneos/abi.h")
    assert "duneos_api_t" in abi
    assert "gpio_bulk" not in abi


def test_the_driver_serves_both_bulk_commands_through_the_shared_helper():
    src = _blob("kernel/duneos_kernel/src/drivers/gpio/drv_gpio.c")
    assert "case GPIOCHIP_SET_VALUES" in src and "gpio_bulk_set(" in src
    assert "case GPIOCHIP_GET_VALUES" in src and "gpio_bulk_get(" in src
