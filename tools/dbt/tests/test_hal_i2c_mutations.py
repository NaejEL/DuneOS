"""HAL-LL-01 LL-5 (AC16, AC20) — the host suite of the I2C engine fails when the engine is broken.

tests/host/test_hal_ll_i2c.c runs the shipped engine (arch/xtensa_esp32s3/hal/ll_i2c_xfer.h) against
a register-level fake of the I2C block. A test of that kind is only worth what it catches, so each
case here breaks the engine's text in one way a real change could (a NACK ignored, a STOP not
sent, a timeout that is not bounded, a FIFO overrun, the filter set after the timing...) and requires
the suite to fail on it: compiled with gcc in tmp_path, from the git index (LEG-38), never from
the working tree and never through tools/dbt.py.
"""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
ENGINE = "arch/xtensa_esp32s3/hal/ll_i2c_xfer.h"
FILES = [
    ENGINE,
    "tests/host/test_hal_ll_i2c.c",
    "tests/host/tassert.h",
    "tests/host/fake_i2c/hal/i2c_ll.h",
    "tests/host/fake_i2c/hal/i2c_types.h",
    "tests/host/fake_i2c/soc/soc_caps.h",
]
CHIPS = ("ESP32", "S3", "P4")


def indexed(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def stage(tmp_path: Path, engine: str) -> Path:
    for path in FILES:
        dest = tmp_path / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(engine if path == ENGINE else indexed(path))
    return tmp_path


def run_suite(root: Path, chip: str) -> tuple[int, str]:
    exe = root / f"suite_{chip}"
    build = subprocess.run(
        ["gcc", "-std=c17", "-O1", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L",
         f"-DFAKE_{chip}", "-DLL_I2C_HOST_TEST", "-pthread",
         f"-I{root / 'arch/xtensa_esp32s3/hal'}", f"-I{root / 'tests/host/fake_i2c'}",
         f"-I{root / 'tests/host'}", str(root / "tests/host/test_hal_ll_i2c.c"), "-o", str(exe)],
        capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    return run.returncode, run.stdout + run.stderr


def apply(text: str, edits) -> str:
    for old, new in edits:
        assert text.count(old) == 1, f"the mutation anchor is not in the engine exactly once: {old!r}"
        text = text.replace(old, new)
    return text


# (name, [(old, new)], chips on which the suite must fail)
MUTATIONS = [
    ("a NACK is ignored",
     [("        if (got & LL_I2C_EV_NACK)\n            return -ENXIO;\n", "")], CHIPS),
    ("the address is not checked for an ACK",
     [("(uint8_t)(n + (first ? 1u : 0u)), true, 0)", "(uint8_t)(n + (first ? 1u : 0u)), false, 0)")], CHIPS),
    ("no STOP after a NACK",
     [("        bool stopped = ll_i2c_stop_after_nack(x);\n", "        bool stopped = true;\n")], CHIPS),
    ("the wait has no deadline",
     [("            if (late)\n", "            if (late && 0)\n")], CHIPS),
    ("a software timeout does not reset the controller",
     [("    } else if (rc) {\n        ll_i2c_recover(x, true);\n    }\n", "    }\n")], CHIPS),
    ("a reset does not clear the bus",
     [("    if (clear_bus)\n        x->env->clear_bus(x->ctx);", "    (void)clear_bus;")], ("ESP32", "S3")),
    ("the hardware recovery does not clear the bus",
     [("    if (clear_bus) {\n        i2c_ll_master_clr_bus(", "    if (clear_bus && 0) {\n        i2c_ll_master_clr_bus(")], ("P4",)),
    ("the SCL timeout reports EIO",
     [("        if (got & LL_I2C_EV_TIMEOUT)\n            return -ETIMEDOUT;", "        if (got & LL_I2C_EV_TIMEOUT)\n            return -EIO;")], CHIPS),
    ("arbitration lost reports a timeout",
     [("        if (got & LL_I2C_EV_ARBITRATION)\n            return -EIO;", "        if (got & LL_I2C_EV_ARBITRATION)\n            return -ETIMEDOUT;")], CHIPS),
    ("a read segment is longer than the FIFO",
     [("#define LL_I2C_READ_CHUNK     30u", "#define LL_I2C_READ_CHUNK     40u")], CHIPS),
    ("a write chunk ignores the address byte",
     [("uint32_t room = I2C_LL_FIFO_LEN - (first ? 1u : 0u);", "uint32_t room = I2C_LL_FIFO_LEN;")], CHIPS),
    ("the last byte of a read is ACKed (STOP-independent chips)",
     [("false, rem > 1 ? 0 : 1), c++);", "false, 0), c++);")], ("ESP32",)),
    ("the last byte of a read is ACKed (the others)",
     [("ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 1), c++);\n            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);\n            s->nrd = (uint8_t)rem;",
       "ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 0), c++);\n            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);\n            s->nrd = (uint8_t)rem;")], ("S3", "P4")),
    ("the last byte of a single-list write then read is ACKed",
     [("ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 1), c++);\n            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);\n            s->nrd = (uint8_t)j->rxn;",
       "ll_i2c_cmd(I2C_LL_CMD_READ, 1, false, 0), c++);\n            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_STOP, 0, false, 0), c++);\n            s->nrd = (uint8_t)j->rxn;")], ("S3", "P4")),
    ("the RX FIFO is not drained after a segment",
     [("            i2c_ll_read_rxfifo(hw, rxp, seg.nrd);\n", "            *rxp = 0xEE;\n")], CHIPS),
    ("the read has no repeated start",
     [("            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_RESTART, 0, false, 0), c++);\n"
       "            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);\n            j->started_r = true;",
       "            i2c_ll_master_write_cmd_reg(hw, ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);\n            j->started_r = true;")], CHIPS),
    ("a STOP-independent write never sends its STOP",
     [("            j->phase = LL_I2C_PHASE_STOP;\n        }\n    } else if (j->phase == LL_I2C_PHASE_READ)",
       "            j->phase = LL_I2C_PHASE_DONE;\n        }\n    } else if (j->phase == LL_I2C_PHASE_READ)")], ("ESP32",)),
    ("the handler leaves the status set",
     [("    i2c_ll_clear_intr_mask(x->hw, st);\n    __atomic_fetch_or", "    __atomic_fetch_or")], CHIPS),
    ("the handler takes bits that are not its own",
     [("    st &= LL_I2C_EV_ALL;\n", "")], CHIPS),
    ("the interrupt does not cover an END",
     [("    i2c_ll_enable_intr_mask(hw, LL_I2C_EV_ALL);", "    i2c_ll_enable_intr_mask(hw, LL_I2C_EV_COMPLETE);")], CHIPS),
    ("the controller clock is not enabled again after a reset",
     [("    x->env->set_source(x->ctx);\n", "")], CHIPS),
    ("the filter is set after the timing",
     [("    i2c_ll_master_set_filter(hw, LL_I2C_FILTER_CYCLES);\n", ""),
      ("    i2c_ll_master_set_fractional_divider(hw, 0, 0);\n",
       "    i2c_ll_master_set_fractional_divider(hw, 0, 0);\n    i2c_ll_master_set_filter(hw, LL_I2C_FILTER_CYCLES);\n")], CHIPS),
    ("the probe's SCL timeout is not clamped",
     [("    if (x->tout_probe_reg > I2C_LL_MAX_TIMEOUT)\n        x->tout_probe_reg = I2C_LL_MAX_TIMEOUT;\n", "")], CHIPS),
    ("a probe keeps the transfer's SCL timeout",
     [("(j->probe ? x->tout_probe_reg : x->tout_reg)", "x->tout_reg")], CHIPS),
    ("no update before a start (chips that need one)",
     [("    i2c_ll_update(x->hw);\n    i2c_ll_start_trans(x->hw);", "    i2c_ll_start_trans(x->hw);")], ("S3", "P4")),
    ("the probe is sent as a read address",
     [("            a = (uint8_t)(j->addr << 1);\n            i2c_ll_write_txfifo(hw, &a, 1);",
       "            a = (uint8_t)((j->addr << 1) | (j->probe ? 1u : 0u));\n            i2c_ll_write_txfifo(hw, &a, 1);")], CHIPS),
    ("the read address is not checked for an ACK",
     [("ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);\n            j->started_r = true;",
       "ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, false, 0), c++);\n            j->started_r = true;")], CHIPS),
    ("the read address of a single list is not checked for an ACK",
     [("ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, true, 0), c++);\n            if (j->rxn > 1)",
       "ll_i2c_cmd(I2C_LL_CMD_WRITE, 1, false, 0), c++);\n            if (j->rxn > 1)")], ("S3", "P4")),
    ("a completion wins over a NACK",
     [("        if (got & LL_I2C_EV_NACK)\n            return -ENXIO;\n        if (got & LL_I2C_EV_TIMEOUT)",
       "        if ((got & need) && !(got & LL_I2C_EV_TIMEOUT))\n            return 0;\n        if (got & LL_I2C_EV_NACK)\n            return -ENXIO;\n        if (got & LL_I2C_EV_TIMEOUT)")], CHIPS),
    ("one deadline for the whole transfer",
     [("    while (j->phase != LL_I2C_PHASE_DONE) {\n", "    uint64_t t0 = x->env->now_us();\n    while (j->phase != LL_I2C_PHASE_DONE) {\n"),
      ("uint64_t deadline = x->env->now_us() + ll_i2c_bound_us(", "uint64_t deadline = t0 + ll_i2c_bound_us(")], CHIPS),
    ("the bound forgets the bytes of the segment",
     [("    return 2u * ((uint64_t)(bytes + 4u)", "    return 2u * ((uint64_t)((bytes & 0u) + 4u)")], CHIPS),
    ("a late interrupt is a timeout",
     [("    bool late = false;", "    bool late = true;")], CHIPS),
    ("the STOP after a NACK is not waited for",
     [("    if (ll_i2c_wait_segment(x, deadline, LL_I2C_EV_COMPLETE) != 0)\n        return false;\n", "    (void)deadline;\n")], CHIPS),
    ("a STOP after a NACK that failed is not recovered",
     [("        if (!stopped)\n            ll_i2c_recover(x, true);\n", "        if (!stopped)\n            (void)0;\n")], CHIPS),
    ("the handler overwrites what an earlier interrupt recorded",
     [("    __atomic_fetch_or(&x->events, st, __ATOMIC_ACQ_REL);", "    x->events = st;")], CHIPS),
    ("the hardware bus clear has no bound",
     [("            if (x->env->now_us() - t0 > LL_I2C_CLEAR_WAIT_US) {\n                i2c_ll_master_clr_bus(x->hw, 0, false);\n                break;\n            }\n",
       "            (void)t0;\n")], ("P4",)),
    ("the last millisecond is rounded down to zero",
     [("(deadline_us - now + 999u) / 1000u", "(deadline_us - now) / 1000u")], CHIPS),
    ("the hardware bus clear is used where its done bit is wired to false",
     [("#if defined(I2C_LL_SUPPORT_HW_FSM_RST) && I2C_LL_SUPPORT_HW_FSM_RST && \\\n    defined(I2C_LL_SUPPORT_HW_CLR_BUS) && I2C_LL_SUPPORT_HW_CLR_BUS",
       "#if defined(I2C_LL_SUPPORT_HW_CLR_BUS)")], ("S3",)),
    ("the SCL timeout is set before the bus timing, which overwrites it",
     [("    if (j->probe)\n        i2c_ll_master_set_bus_timing(hw, &x->clk_probe);\n    i2c_ll_set_tout(hw, (int)(j->probe ? x->tout_probe_reg : x->tout_reg));\n",
       "    i2c_ll_set_tout(hw, (int)(j->probe ? x->tout_probe_reg : x->tout_reg));\n    if (j->probe)\n        i2c_ll_master_set_bus_timing(hw, &x->clk_probe);\n")], CHIPS),
    ("the bus speed is not given back after a failed probe",
     [("    if (j->probe)\n        i2c_ll_master_set_bus_timing(hw, &x->clk_run);\n", "    if (j->probe && !rc)\n        i2c_ll_master_set_bus_timing(hw, &x->clk_run);\n")], CHIPS),
    ("the probe runs at the bus speed",
     [("    if (j->probe)\n        i2c_ll_master_set_bus_timing(hw, &x->clk_probe);\n", "")], CHIPS),
    ("a write then a read is never one list",
     [("#if !LL_I2C_STOP_INDEP\n        /* Write then read in one", "#if 0\n        /* Write then read in one")], ("S3", "P4")),
    ("a single list takes a write the FIFO cannot hold",
     [("n + 2u <= I2C_LL_FIFO_LEN)", "n + 2u <= I2C_LL_FIFO_LEN + 1u)")], ("S3", "P4")),
    ("the state machine is not reset after a NACK that aborts a write (P4, as ESP-IDF's driver does)",
     [("            i2c_ll_master_fsm_rst(hw);\n#elif !LL_I2C_STOP_INDEP", "            (void)hw;\n#elif !LL_I2C_STOP_INDEP")], ("P4",)),
    ("the controller is not reset after a NACK that aborts a write (S3, as ESP-IDF's driver does)",
     [("            ll_i2c_recover(x, false);\n#endif\n    } else if (rc)", "            (void)x;\n#endif\n    } else if (rc)")], ("S3",)),
    ("the hardware reset does not run on the chip that has one",
     [("    i2c_ll_master_fsm_rst(x->hw);\n", "")], ("P4",)),
]


@pytest.fixture(scope="module")
def engine() -> str:
    return indexed(ENGINE)


@pytest.mark.parametrize("chip", CHIPS)
def test_the_suite_passes_on_the_shipped_engine(tmp_path, engine, chip):
    code, out = run_suite(stage(tmp_path, engine), chip)
    assert code == 0, out
    assert "0 failed" in out


@pytest.mark.parametrize("name,edits,chips", MUTATIONS, ids=[m[0] for m in MUTATIONS])
def test_the_suite_fails_when_the_engine_is_broken(tmp_path, engine, name, edits, chips):
    mutant = apply(engine, edits)
    assert mutant != engine
    root = stage(tmp_path, mutant)
    for chip in chips:
        code, out = run_suite(root, chip)
        assert code != 0, f"{name!r} survives on {chip}: the suite passes on a broken engine\n{out}"
        shutil.rmtree(root / f"suite_{chip}", ignore_errors=True)
