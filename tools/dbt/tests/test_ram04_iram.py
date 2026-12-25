"""RAM-04: ISR code in flash is safe only while no IRAM function reaches it.

sdkconfig.defaults moves the ringbuffer ISR functions, the I2C master and GDMA ISR
handlers and the libc lock API out of IRAM. Code that runs with the flash cache
disabled (an IRAM_ATTR function, an ISR registered ESP_INTR_FLAG_IRAM) must not call
what moved; the audit is in ADR 008's RAM-04 addendum, this pins it from the git index.
"""

import re

from test_ram02_static_ram import (  # noqa: E402
    blob, function_bodies, strip_comments, tracked)

MOVED_CALL = re.compile(
    r"\b(?:xRingbuffer\w*|vRingbuffer\w*|_lock_\w+|__retarget_lock_\w+|"
    r"i2c_master_\w+|i2c_(?:new|del)_\w+|gdma_\w+)\s*\(")
ENCODER = "arch/xtensa_esp32s3/hal/hal_encoder.c"
INPUT = "kernel/duneos_kernel/src/drivers/input/drv_input.c"
ADOPTED = ("RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH", "I2C_MASTER_ISR_HANDLER_IN_IRAM",
           "SPI_SLAVE_ISR_IN_IRAM", "GDMA_ISR_HANDLER_IN_IRAM", "LIBC_LOCKS_PLACE_IN_IRAM")


def iram_function_names(src):
    """Every function carrying IRAM_ATTR, on its definition or only on a prototype."""
    names = set()
    for m in re.finditer(r"\bIRAM_ATTR\b", src):
        head = re.match(r"[^;={}()]*?(\w+)\s*\(", src[m.end():])
        if head:
            names.add(head.group(1))
    return names


def moved_code_violations(src):
    """An IRAM function, or a same-file function it calls directly, that calls moved code."""
    src = strip_comments(src)
    bodies = function_bodies(src)
    bad = []
    for name in sorted(iram_function_names(src)):
        body = bodies.get(name)
        if body is None:
            continue
        call = MOVED_CALL.search(body)
        if call:
            bad.append(f"{name}() calls {call.group(0)}")
            continue
        for helper in re.findall(r"\b(\w+)\s*\(", body):
            if helper != name and helper in bodies:
                call = MOVED_CALL.search(bodies[helper])
                if call:
                    bad.append(f"{name}() calls {helper}() which calls {call.group(0)}")
                    break
    return bad


def test_no_iram_function_calls_code_that_moved_to_flash():
    found = []
    for path in tracked("kernel", "arch", "platform", "lib"):
        found += [f"{path}: {v}" for v in moved_code_violations(blob(path))]
    assert found == []


def test_the_encoder_callback_reaches_none_of_it():
    bodies = function_bodies(strip_comments(blob(ENCODER)))
    assert "pcnt_event_cb" in bodies
    assert MOVED_CALL.search(bodies["pcnt_event_cb"]) is None


def test_the_input_push_called_from_the_encoder_isr_reaches_none_of_it():
    bodies = function_bodies(strip_comments(blob(INPUT)))
    pushers = {n: b for n, b in bodies.items() if "osal_yield_from_isr" in b}
    assert pushers
    for name, body in pushers.items():
        assert MOVED_CALL.search(body) is None, name


def test_the_checker_catches_a_planted_call():
    for call in ("xRingbufferSendFromISR(r, p, 1, 0)", "_lock_acquire(&l)",
                 "__retarget_lock_acquire(l)", "i2c_master_transmit(h, b, 1, 10)",
                 "gdma_start(c, 0)"):
        planted = f"static void IRAM_ATTR isr(void *a)\n{{\n    {call};\n}}\n"
        assert moved_code_violations(planted) == [f"isr() calls {call.split('(')[0]}("]
    clean = ("static void IRAM_ATTR isr(void *a)\n{\n    (void)a;\n}\n"
             "static void task(void)\n{\n    _lock_acquire(&l);\n}\n")
    assert moved_code_violations(clean) == []


def test_the_checker_sees_an_attribute_on_the_prototype_only():
    planted = ("static void IRAM_ATTR isr(void *a);\n"
               "static void isr(void *a)\n{\n    xRingbufferSendFromISR(r, a, 1, 0);\n}\n")
    assert moved_code_violations(planted) == ["isr() calls xRingbufferSendFromISR("]


def test_the_checker_follows_one_level_of_same_file_helpers():
    planted = ("static void helper(void)\n{\n    _lock_acquire(&l);\n}\n"
               "static void IRAM_ATTR isr(void *a)\n{\n    helper();\n}\n")
    assert moved_code_violations(planted) == ["isr() calls helper() which calls _lock_acquire("]
    unrelated = ("static void helper(void)\n{\n    _lock_acquire(&l);\n}\n"
                 "static void IRAM_ATTR isr(void *a)\n{\n    (void)a;\n}\n")
    assert moved_code_violations(unrelated) == []


def test_no_adopted_option_is_overridden_by_a_board():
    for path in tracked("boards", suffix="board.yaml"):
        text = blob(path)
        for option in ADOPTED:
            assert option not in text, (path, option)


WANTED = {
    "CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH": "y",
    "CONFIG_I2C_MASTER_ISR_HANDLER_IN_IRAM": "n",
    "CONFIG_SPI_SLAVE_ISR_IN_IRAM": "n",
    "CONFIG_GDMA_ISR_HANDLER_IN_IRAM": "n",
    "CONFIG_LIBC_LOCKS_PLACE_IN_IRAM": "n",
}


def test_defaults_declare_the_adopted_options():
    text = blob("sdkconfig.defaults").splitlines()
    for sym, val in WANTED.items():
        assert f"{sym}={val}" in text, sym
