"""HAL-LL-01 — the host suites of the encoder, RMT and I2S code fail when that code is broken.

Each case breaks one rule of a shipped file (an interrupt acknowledged too late, a frame with no end, a
buffer not blanked, a deadline off by one...), compiles the suite of tests/host that runs the file and
requires it to fail. Everything is read from the git index (LEG-38), never through tools/dbt.py.
"""

import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
HAL = "arch/xtensa_esp32s3/hal/"
KERNEL = "kernel/duneos_kernel/"

# suite: (the files staged next to each other, the test, extra sources, include paths, defines)
SUITES = {
    "pcnt": ([HAL + "ll_pcnt_enc.h"], "test_hal_ll_pcnt.c", [KERNEL + "src/drivers/input/enc_decode.c"],
             ["tests/host/fake_pcnt", KERNEL + "src/drivers/input"], ["-DLL_PCNT_HOST_TEST"]),
    "rmt": ([HAL + f for f in ("hal_ir.c", "hal_ledstrip.c", "ll_rmt.c", "ll_rmt.h", "ll_rmt_xfer.h")],
            "test_hal_ll_rmt.c", [KERNEL + "src/drivers/ir/rf_tx_pack.c", "lib/ledstrip/ledstrip_core.c"],
            ["tests/host/fake_rmt", KERNEL + "include", "lib/ledstrip/include"], []),
    "i2s": ([HAL + f for f in ("hal_i2s.c", "ll_pcm_ring.h", "ll_i2s_div.h")], "test_hal_ll_i2s.c", [],
            ["tests/host/fake_i2s", KERNEL + "include"], []),
}
SUITES["rmt-esp32"] = (*SUITES["rmt"][:4], ["-DFAKE_ESP32"])

# (name, suite, file, old, new)
MUTATIONS = [
    ("the position is read before the interrupt is cleared", "pcnt", "ll_pcnt_enc.h",
     "    pcnt_ll_clear_intr_status(hw, mine);\n    *position", "    *position"),
    ("no event at zero", "pcnt", "ll_pcnt_enc.h", "    pcnt_ll_enable_zero_cross_event(hw, LL_ENC_UNIT_EVENTS, true);\n", ""),
    ("the seam of the position is a jump", "pcnt", "ll_pcnt_enc.h", "        moved += LL_ENC_POSITION_SPAN;\n", "        moved += 0;\n"),
    ("the position's limit comparators are off", "pcnt", "ll_pcnt_enc.h",
     "    pcnt_ll_enable_high_limit_event(hw, LL_ENC_UNIT_POSITION, true);\n", ""),
    ("a start keeps the old position", "pcnt", "ll_pcnt_enc.h", "    e->last = 0;\n", ""),
    ("a frame has no end marker", "rmt", "ll_rmt_xfer.h", "    at[n] = 0;\n", ""),
    ("the refill writes the wrong half", "rmt", "ll_rmt_xfer.h", "t->off = (uint16_t)((t->off + room) % (2u * t->half));", "t->off = 0;"),
    ("the threshold interrupt is never asked for", "rmt", "ll_rmt_xfer.h", "RMT_LL_EVENT_TX_THRES(t->ch), !ended);", "RMT_LL_EVENT_TX_THRES(t->ch), false);"),
    ("a halted transmitter keeps going", "rmt", "ll_rmt_xfer.h", "    rmt_ll_tx_stop(t->hw, t->ch);\n", ""),
    ("the ESP32's transmitter keeps its symbols", "rmt-esp32", "ll_rmt_xfer.h", "    memset(t->mem, 0, 2u * t->half * sizeof(*t->mem));\n", ""),
    ("the receiver reads one half twice", "rmt", "ll_rmt_xfer.h", "        r->off = (uint16_t)(LL_RMT_RX_HALF - r->off);\n", "        r->off = 0;\n"),
    ("the memory is read while the receiver owns it", "rmt", "ll_rmt.c", "                ll_rmt_rx_arm(&in->x, in->filter_ticks, in->idle_ticks);\n            osal", "                (void)0;\n            osal"),
    ("the clock stays on after the last channel", "rmt", "ll_rmt.c", "    ll_clk_src_disable(RMT_CLK_SRC);\n}\n\n/* The first", "}\n\n/* The first"),
    ("the strip sends the lowest bit first", "rmt", "hal_ledstrip.c", "(7u - (i & 7u))", "(i & 7u)"),
    ("a played buffer is not blanked", "i2s", "hal_i2s.c", "            memset(buf_at((first + i) % s.descs), 0, buf_bytes(s.channels));\n", "            (void)first;\n"),
    ("only the last of several played buffers is blanked", "i2s", "ll_pcm_ring.h", "    *first = (uint8_t)((r->last + 1u) % r->n);\n    r->last = index;", "    *first = index;\n    count = 1;\n    r->last = index;"),
    ("a writer keeps a buffer the DMA is in", "i2s", "ll_pcm_ring.h", "return !ll_pcm_ring_passed(r, slot->deadline - 1u);", "return !ll_pcm_ring_passed(r, slot->deadline + 1u);"),
    ("the newest buffer is handed out first", "i2s", "ll_pcm_ring.h", "slot->index = (uint8_t)((r->last + r->n - r->ready + 1u) % r->n);", "slot->index = r->last;"),
    ("a drain returns a buffer early", "i2s", "hal_i2s.c", "ll_pcm_ring_passed(&s.ring, s.out_by + 1u)", "ll_pcm_ring_passed(&s.ring, s.out_by - 1u)"),
    ("a new start plays what a stop dropped", "i2s", "hal_i2s.c", "            memset(buf_at(i), 0, buf_bytes(s.channels));\n    s.pos = 0;", "            (void)i;\n    s.pos = 0;"),
    ("a refused format is not rolled back", "i2s", "hal_i2s.c", "            if (ring_alloc() != 0)\n", "            if (true)\n"),
    ("the ring is freed under the DMA", "i2s", "hal_i2s.c", "    if (channels < 1 || channels > SLOTS) return -EINVAL;\n    halt();\n", "    if (channels < 1 || channels > SLOTS) return -EINVAL;\n"),
    ("mono recording takes the right slot", "i2s", "hal_i2s.c", "&from[SLOTS * i]", "&from[SLOTS * i + 1u]"),
]


def indexed(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def indexed_under(prefix: str) -> list[str]:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", "--", prefix],
                          capture_output=True, check=True).stdout.decode().split()


def run(tmp_path: Path, suite: str, broken=None) -> int:
    staged, test, sources, includes, defines = SUITES[suite]
    stage = tmp_path / "stage"
    stage.mkdir()
    for path in staged:
        text = indexed(path)
        if broken and path.endswith("/" + broken[0]):
            assert text.count(broken[1]) == 1, f"the text to break is not in {path} exactly once: {broken[1]!r}"
            text = text.replace(broken[1], broken[2])
        (stage / Path(path).name).write_text(text)
    for path in {test and "tests/host/" + test, "tests/host/tassert.h", *sources, *(p for i in includes for p in indexed_under(i))}:
        dest = tmp_path / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(indexed(path))
    exe = tmp_path / "suite"
    build = subprocess.run(
        ["gcc", "-std=c17", "-O1", "-D_POSIX_C_SOURCE=200809L", *defines, *(f"-I{tmp_path / i}" for i in includes),
         f"-I{stage}", str(tmp_path / "tests/host" / test), *(str(tmp_path / s) for s in sources), "-o", str(exe)],
        capture_output=True, text=True)
    assert build.returncode == 0, build.stderr[-1500:]
    try:
        return subprocess.run([str(exe)], capture_output=True, timeout=30).returncode
    except subprocess.TimeoutExpired:
        return -1


@pytest.mark.parametrize("suite", sorted(SUITES))
def test_the_shipped_files_pass(tmp_path, suite):
    assert run(tmp_path, suite) == 0


@pytest.mark.parametrize("name,suite,file,old,new", MUTATIONS, ids=[m[0] for m in MUTATIONS])
def test_a_broken_file_is_caught(tmp_path, name, suite, file, old, new):
    assert run(tmp_path, suite, (file, old, new)) != 0, f"not caught: {name}"
