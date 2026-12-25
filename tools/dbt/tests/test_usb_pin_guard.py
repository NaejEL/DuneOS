"""The ESP32-P4's connector pads (GPIO24-27) are never touched by an ESP-IDF pin function while
the PHYs are swapped.

`gpio_ll_func_sel()` and `gpio_ll_pullup_dis()` of ESP-IDF's esp32p4 port write the USB pad and
pull-up bits of the controller their pin number belongs to by default (GPIO24/25: USB-Serial-JTAG,
GPIO26/27: the OTG controller). The Guition keeps the OTG controller on PHY 0, so configuring
UART1 on GPIO26/27 switched its pad off, and a microsecond is enough for the receiver to read a bus
reset. Every kernel pin path asks `duneos_hal_usb_pin_shared()` first, uses the answer, and
configures such a pin with `duneos_hal_usb_pin_raw_*` (hal_usb_pin.c: plain IO MUX and GPIO matrix
writes). The raw file itself is exercised by tests/host/test_usb_pin_raw.c against a register
model; this file reads the git index and checks the call sites.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
RAW = "arch/riscv32/hal/hal_usb_pin.c"
CORE = "arch/riscv32/hal/hal_usb.c"

# Every ESP-IDF function that can reach gpio_ll_func_sel() / gpio_ll_pullup_dis(), in 6.1.1.
PIN_FUNCS = (
    r"gpio_config|gpio_reset_pin|gpio_set_direction|gpio_set_pull_mode|gpio_pullup_en|gpio_pullup_dis|"
    r"gpio_pulldown_en|gpio_pulldown_dis|gpio_input_enable|gpio_output_enable|gpio_output_disable|"
    r"gpio_config_as_analog|gpio_func_sel|gpio_iomux_in|gpio_iomux_out|gpio_matrix_in|gpio_matrix_out|"
    r"gpio_matrix_input|gpio_matrix_output|gpio_hold_en|gpio_hold_dis|gpio_sleep_[a-z_]+|"
    r"gpio_set_level_[a-z_]+|gpio_od_[a-z_]+|uart_set_pin|uart_set_pin6|_uart_set_pin6|"
    r"gpio_hal_[a-z_]+|gpio_ll_[a-z_]+|esp_rom_gpio_[a-z_]+|rtc_gpio_[a-z_]+|lp_gpio_[a-z_]+|"
    r"gpio_pad_[a-z_]+|PIN_FUNC_SELECT|PIN_INPUT_[A-Z]+|PIN_PULL[A-Z]+_[A-Z]+"
)
PIN_CALL = re.compile(rf"\b({PIN_FUNCS})\s*\(")
PREDICATE = re.compile(r"\bduneos_hal_usb_pin_(?:shared|bus)\s*\(")
# The answer must be used: an `if`, an assignment, a boolean operator or a return.
PREDICATE_USED = re.compile(
    r"(?:\bif\s*\(|\bwhile\s*\(|[=!&|?:,]|\breturn\b)\s*\(?\s*!?\s*\(?\s*"
    r"duneos_hal_usb_pin_(?:shared|bus)\s*\(")
# The only ESP-IDF names the raw routines may use: none (they call no function but their own).
RAW_ALLOWED_INCLUDES = {
    '"board_config.h"', '"duneos/hal_usb_pin.h"', '"soc/gpio_pins.h"', '"soc/gpio_sig_map.h"',
    '"soc/gpio_struct.h"', '"soc/io_mux_reg.h"', '"soc/io_mux_struct.h"',
}
USB_BIT_NAMES = re.compile(r"usb_pad_enable|pad_pull_override|dp_pullup|dm_pullup|USB_WRAP|USB_SERIAL_JTAG")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip(text: str) -> str:
    """Comments and string literals out, line structure kept."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', text)


def _files() -> list[str]:
    paths = _git("ls-files", "arch", "kernel", "platform", "lib").splitlines()
    return [p for p in paths if p.endswith((".c", ".h"))]


def _bodies(code: str):
    """Function bodies: a `{` at depth 0 right after a `)`, brace on the signature line included."""
    depth = 0
    start = None
    for i, ch in enumerate(code):
        if ch == "{":
            if depth == 0:
                before = code[:i].rstrip()
                start = i if before.endswith(")") else None
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0 and start is not None:
                head = code[:start].rstrip()
                name = re.search(r"(\w+)\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*$", head)
                yield (name.group(1) if name else "?"), code[start:i + 1]
                start = None


def _args(body: str, at: int) -> list[str]:
    """The top-level arguments of the call whose `(` is the first one at or after `at`."""
    i = body.index("(", at)
    depth, cur, out = 0, "", []
    for ch in body[i:]:
        if ch == "(":
            depth += 1
            if depth == 1:
                continue
        elif ch == ")":
            depth -= 1
            if depth == 0:
                out.append(cur)
                return [a.strip() for a in out]
        elif ch == "," and depth == 1:
            out.append(cur)
            cur = ""
            continue
        cur += ch
    return [a.strip() for a in out]


def _norm(expr: str) -> str:
    return re.sub(r"\(\s*\w+_t\s*\)|\s+", "", expr)


def _aliases(body: str) -> dict[str, str]:
    return {m.group(1): _norm(m.group(2))
            for m in re.finditer(r"\b(?:const\s+)?\w+\s+(\w+)\s*=\s*(\([\w\s]+\)\s*\w[\w>.\-\[\]]*|\w[\w>.\-\[\]]*)\s*;",
                                 body)}


def test_the_raw_routines_call_no_function_and_name_no_usb_bit():
    code = _strip(_git("show", f":{RAW}"))
    includes = set(re.findall(r'#include\s+("[^"]+"|<[^>]+>)', _git("show", f":{RAW}")))
    assert includes <= RAW_ALLOWED_INCLUDES, f"unexpected includes in {RAW}: {includes - RAW_ALLOWED_INCLUDES}"
    own = {name for name, _ in _bodies(code)}
    called = {m.group(1) for m in re.finditer(r"\b([A-Za-z_]\w*)\s*\(", code)} - {"if", "while", "for", "sizeof"}
    foreign = called - own
    assert not foreign, f"{RAW} calls functions it does not define: {sorted(foreign)}"
    assert not USB_BIT_NAMES.search(code), f"{RAW} names a USB controller's pad bit"
    assert "IO_MUX.gpio[gpio].mcu_sel = PIN_FUNC_GPIO" in code


def test_every_esp_idf_pin_call_is_behind_a_used_answer_about_that_pin():
    bad = []
    seen_calls = 0
    for path in _files():
        if path in (RAW, CORE):
            continue
        code = _strip(_git("show", f":{path}"))
        for name, body in _bodies(code):
            calls = list(PIN_CALL.finditer(body))
            if not calls:
                continue
            seen_calls += len(calls)
            where = f"{path}:{name}"
            used = PREDICATE_USED.search(body)
            if not used or used.start() > calls[0].start():
                bad.append(f"{where}: no used duneos_hal_usb_pin_shared() answer before the first pin call")
                continue
            asked = {_norm(a) for m in PREDICATE.finditer(body) for a in _args(body, m.end() - 1)[:1]}
            alias = _aliases(body)
            for call in calls:
                args = _args(body, call.end() - 1)
                pins = [a for a in args[1:3] if call.group(1).startswith("uart")] if call.group(1).startswith("uart") \
                    else args[:1]
                for pin in pins:
                    # `raw ? UART_PIN_NO_CHANGE : pin` keeps the pin out of the call
                    m = re.match(r"\w+\?UART_PIN_NO_CHANGE:(.+)$", _norm(pin))
                    ident = m.group(1) if m else _norm(pin)
                    if ident in ("UART_PIN_NO_CHANGE", "-1") or ident.isdigit():
                        continue
                    if ident.startswith("&") or ident.startswith("*"):
                        continue   # a config struct: the answer above is the check
                    if ident not in asked and alias.get(ident) not in asked:
                        bad.append(f"{where}: {call.group(1)}({ident}) on a pin the answer was not asked about")
    assert seen_calls, "the scan found no pin call at all: the pattern is broken"
    assert not bad, "\n".join(bad)


def test_the_scanner_catches_the_ways_the_defect_comes_back():
    ignored = "int f(int pin) {\n  duneos_hal_usb_pin_shared(pin);\n  gpio_reset_pin(pin);\n}"
    wrong_pin = "int f(int a, int b) {\n  if (duneos_hal_usb_pin_shared(a)) return 0;\n  gpio_reset_pin(b);\n}"
    one_liner = "static inline int f(int p) { return gpio_pullup_dis(p); }"
    brace_on_signature = "int f(int p) { if (duneos_hal_usb_pin_shared(p)) return 0;\n return gpio_func_sel(p, 1); }"
    for src, expect_bad in ((ignored, True), (wrong_pin, True), (one_liner, True), (brace_on_signature, False)):
        bodies = list(_bodies(src))
        assert bodies, src
        body = bodies[0][1]
        calls = list(PIN_CALL.finditer(body))
        assert calls, src
        used = PREDICATE_USED.search(body)
        asked = {_norm(a) for m in PREDICATE.finditer(body) for a in _args(body, m.end() - 1)[:1]}
        pin = _norm(_args(body, calls[0].end() - 1)[0])
        bad = (not used) or used.start() > calls[0].start() or pin not in asked
        assert bad is expect_bad, src


def test_a_board_with_the_connector_gives_gpio24_to_27_only_to_a_uart():
    """Other roles (SPI, I2C, SDMMC, I2S, LEDC, display, key matrices) are configured inside
    ESP-IDF drivers this scan cannot see: no pin of any of them, single or in a list, may land on
    the connector's pads."""
    def walk(node, chain):
        if isinstance(node, dict):
            for key, value in node.items():
                yield from walk(value, chain + [str(key)])
        elif isinstance(node, list):
            for item in node:
                yield from walk(item, chain)
        elif isinstance(node, int) and not isinstance(node, bool):
            yield chain, node

    checked = 0
    for path in _git("ls-files", "boards").splitlines():
        if not path.endswith("/board.yaml"):
            continue
        cfg = yaml.safe_load(_git("show", f":{path}"))
        usb = (cfg.get("board") or {}).get("usb") or cfg.get("usb") or {}
        if not usb.get("otg_port"):
            continue
        checked += 1
        stray = [(".".join(chain), pin) for chain, pin in walk(cfg, [])
                 if 24 <= pin <= 27 and re.search(r"pin|gpio|row|col", chain[-1])
                 and not any(k.startswith("uart") for k in chain)]
        assert not stray, f"{path}: GPIO24-27 used by a role other than a uart: {stray}"
    assert checked, "no board declares usb.otg_port: this test would prove nothing"
