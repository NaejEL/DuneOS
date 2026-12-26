"""The checks of the RP2350 bare image's log, shared by the board session and by pytest.

`check_boot_log` is AC9 (what the image prints on a RAM load); `check_fault_report` is AC10 (what
it prints after a fault). Both take the text read from the USB serial port and return a list of
problems, empty when the log is as expected.
"""
import re

GPIO_FUNCSEL_NULL = 0x1F          # reset value of GPIOn_CTRL (§9.11.1): the audio pins untouched
CRYSTAL_KHZ = 12000
SYS_KHZ = 150000


def check_boot_log(text: str, audio_pins=(2, 3, 4), board=None) -> list[str]:
    problems = []
    problems += _board_line(text, board)
    chip = re.search(r"chip id ([0-9a-f]{8}), revision (\d+), boot ROM (\d+)", text)
    if not chip:
        problems.append("no stepping / boot ROM line")
    cause = re.search(r"reset cause: (.+?) \(POWMAN", text)
    if not cause:
        problems.append("no reset cause line")
    clocks = re.search(r"clocks: sys (\d+) kHz, crystal (\d+) kHz", text)
    if not clocks:
        problems.append("no measured clocks line")
    else:
        sys_khz, xosc_khz = int(clocks.group(1)), int(clocks.group(2))
        if abs(xosc_khz - CRYSTAL_KHZ) > CRYSTAL_KHZ * 0.01:
            problems.append(f"crystal measures {xosc_khz} kHz, not {CRYSTAL_KHZ} within 1 %")
        if abs(sys_khz - SYS_KHZ) > SYS_KHZ * 0.01:
            problems.append(f"system clock measures {sys_khz} kHz, not {SYS_KHZ} within 1 %")
    for pin in audio_pins:
        m = re.search(rf"gpio{pin} \(audio, never driven\): ctrl ([0-9a-f]{{8}})", text)
        if not m:
            problems.append(f"no read-back of gpio{pin}")
        elif int(m.group(1), 16) & 0x1F != GPIO_FUNCSEL_NULL:
            problems.append(f"gpio{pin} is not at its reset function: ctrl {m.group(1)}")
    if "ready: type help" not in text:
        problems.append("the image never reached its command prompt")
    return problems


def _board_line(text: str, board) -> list[str]:
    """The image printed the name of the board it was built for: a log read from another board is refused."""
    if board is not None and f"board {board}\n" not in text.replace("\r", ""):
        return [f"the log does not say `board {board}`: wrong board, or a log of another image"]
    return []


# Per architecture: the names a fault may carry, and a word only its register dump has.
FAULT_NAMES = {"arm": {"bad": {"BusFault", "HardFault"}, "illegal": {"UsageFault", "HardFault"}},
               "riscv": {"bad": {"LoadFault"}, "illegal": {"IllegalInstruction"}}}
STATUS_WORD = {"arm": "CFSR", "riscv": "mstatus"}
LIMIT_WORD = {"arm": "MSPLIM", "riscv": "PMPADDR1"}


def check_fault_report(text: str, kind: str, arch: str = "arm") -> list[str]:
    problems = []
    if kind == "hang":
        if "=== HANG REPORT ===" not in text:
            problems.append("no hang report")
        elif not re.search(r"last check at \d+ ms: heartbeat core0 \d+", text):
            problems.append("the hang report carries no heartbeat line")
        return problems
    m = re.search(r"=== FAULT REPORT ===\r?\ncore (\d), (\w+) \(exception (\d+)\), task (\S+)", text)
    if not m:
        return ["no fault report"]
    if not re.search(r"pc [0-9a-f]{8}", text) or STATUS_WORD[arch] not in text:
        problems.append("the report lacks the program counter or the fault status")
    expected = FAULT_NAMES[arch][kind]
    if m.group(2) not in expected:
        problems.append(f"{m.group(2)} is not one of {sorted(expected)}")
    return problems


def check_image_log(text: str, image: str, board=None, arch: str = "arm") -> list[str]:
    """The log of one of the scheduler images (bringup, contract, clauses): it named itself, printed the registers of
    both cores, and ended on its verdict line."""
    problems = _board_line(text, board)
    name = {"bringup": "bringup", "contract": "contract", "clauses": "conformance"}[image]
    if f"image {name}, built" not in text:
        problems.append("the image did not name itself")
    for core in (0, 1):
        if not re.search(rf"core {core}: .*{LIMIT_WORD[arch]}", text):
            problems.append(f"no register line for core {core}")
    verdict = re.search(rf"{name} (PASSED|FAILED)", text)
    if not verdict:
        problems.append(f"no `{name} PASSED` or `{name} FAILED` line")
    elif verdict.group(1) == "FAILED":
        problems.append(f"{name} FAILED")
    if image == "clauses" and "faults of tasks PASSED" not in text:
        problems.append("the faults of tasks did not pass")
    return problems
