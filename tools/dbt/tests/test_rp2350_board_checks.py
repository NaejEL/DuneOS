"""SCHED-02 A3 — the board session's log checks, run on logs shaped like the image's output."""
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tests" / "board" / "rp2350"))

from check_log import check_boot_log, check_fault_report  # noqa: E402

GOOD = (
    "DuneOS bare image, RP2350\r\n"
    "chip id 20004927, revision 2, boot ROM 3\r\n"
    "reset cause: power-on (POWMAN 00000010, watchdog reason 0)\r\n"
    "clocks: sys 150002 kHz, crystal 12001 kHz (measured against the crystal)\r\n"
    "gpio2 (audio, never driven): ctrl 0000001f status 00000000\r\n"
    "gpio3 (audio, never driven): ctrl 0000001f status 00000000\r\n"
    "gpio4 (audio, never driven): ctrl 0000001f status 00000000\r\n"
    "ready: type help\r\n")

FAULT = ("\r\n=== FAULT REPORT ===\r\ncore 0, BusFault (exception 5), task -\r\n"
         "r12 00000000 lr 20000a1b pc 20000a2c xpsr 61000000\r\n"
         "CFSR 00008200 HFSR 00000000 MMFAR 00000000 BFAR 00800000\r\n")


def test_a_good_boot_log_has_no_problem():
    assert check_boot_log(GOOD) == []


def test_each_defect_of_a_boot_log_is_named():
    assert any("system clock" in p for p in check_boot_log(GOOD.replace("sys 150002", "sys 120000")))
    assert any("crystal" in p for p in check_boot_log(GOOD.replace("crystal 12001", "crystal 11000")))
    assert any("gpio3" in p for p in check_boot_log(GOOD.replace("gpio3 (audio, never driven): ctrl 0000001f",
                                                                 "gpio3 (audio, never driven): ctrl 00000005")))
    assert any("stepping" in p for p in check_boot_log(GOOD.replace("chip id", "chip")))
    assert any("prompt" in p for p in check_boot_log(GOOD.replace("ready: type help", "")))


def test_a_fault_report_is_read_per_kind():
    assert check_fault_report(FAULT, "bad") == []
    assert check_fault_report(FAULT, "illegal")
    assert check_fault_report("nothing", "bad") == ["no fault report"]
    hang = "=== HANG REPORT ===\r\nlast check at 4100 ms: heartbeat core0 41 core1 0, registered 1, fresh 0\r\n"
    assert check_fault_report(hang, "hang") == []
    assert check_fault_report("", "hang")


def test_a_riscv_fault_and_image_log_are_read_with_their_own_names():
    from check_log import check_image_log
    fault = ("\r\n=== FAULT REPORT ===\r\ncore 0, LoadFault (exception 5), task -\r\n"
             "a4 00000000 ra 20000a1a pc 20000a2c mstatus 00001880\r\n")
    assert check_fault_report(fault, "bad", "riscv") == []
    assert check_fault_report(fault, "illegal", "riscv") and check_fault_report(fault, "bad")
    log = ("image contract, built Dec 26 2026 21:00:00\r\n"
           "core 0: MTVEC 20002c41 PMPCFG 00001c1c PMPADDR0 00000007 PMPADDR1 08020007\r\n"
           "core 1: MTVEC 20002c41 PMPCFG 00001c1c PMPADDR0 00000007 PMPADDR1 08020407\r\ncontract PASSED (0)\r\n")
    assert check_image_log(log, "contract", arch="riscv") == []
    assert check_image_log(log, "contract")


def test_a_board_without_audio_is_checked_without_the_audio_pins():
    no_audio = "\n".join(l for l in GOOD.split("\r\n") if "audio" not in l)
    assert check_boot_log(no_audio, audio_pins=()) == []
    assert any("gpio2" in p for p in check_boot_log(no_audio))


IMAGE_LOG = ("image contract, built Dec 25 2026 21:00:00\r\n"
             "core 0: ACTLR 20000000 CPACR 00f00000 FPCCR c0000000 CCR 00000210 VTOR 20000000\r\n"
             "core 0: MSPLIM 20000100 MPU_CTRL 00000000 PendSV ff SysTick ff\r\n"
             "core 1: ACTLR 20000000 CPACR 00f00000 FPCCR c0000000 CCR 00000210 VTOR 20001000\r\n"
             "core 1: MSPLIM 20001100 MPU_CTRL 00000000 PendSV ff SysTick ff\r\n"
             "contract PASSED (0)\r\n")


def test_an_image_log_is_read_for_its_name_its_registers_and_its_verdict():
    from check_log import check_image_log
    assert check_image_log(IMAGE_LOG, "contract") == []
    assert any("verdict" in p or "PASSED" in p for p in check_image_log(IMAGE_LOG.replace("contract PASSED (0)", ""), "contract"))
    assert "contract FAILED" in check_image_log(IMAGE_LOG.replace("PASSED (0)", "FAILED (3)"), "contract")
    assert any("core 1" in p for p in check_image_log(IMAGE_LOG.replace("core 1:", "core 7:"), "contract"))
    assert any("name itself" in p for p in check_image_log(IMAGE_LOG.replace("image contract", "image x"), "contract"))
    assert any("faults" in p for p in check_image_log(IMAGE_LOG.replace("contract", "conformance"), "clauses"))
