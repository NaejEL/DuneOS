"""HAL-LL-01 — the host suites of the encoder, RMT, I2S and interrupt code fail when that code is broken.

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
    "intr": ([HAL + "ll_intr.c", HAL + "ll_intr.h"], "test_hal_ll_intr.c", [],
             ["tests/host/fake_intr", KERNEL + "include"], ["-D__XTENSA__=1", "-pthread", "-fno-pie", "-no-pie"]),
}
SUITES["gates"] = ([HAL + "ll_gates.c", HAL + "ll_gates.h"], "test_hal_ll_gates.c", [],
                   ["tests/host/fake_gates", KERNEL + "include"], [])
SUITES["analog"] = ([HAL + "ll_analog.c"], "test_hal_ll_analog.c", [],
                    ["tests/host/fake_analog", KERNEL + "include"], ["-DCONFIG_IDF_TARGET_ESP32S3=1", "-pthread"])
SUITES["analog-esp32"] = (*SUITES["analog"][:4], ["-DCONFIG_IDF_TARGET_ESP32=1", "-pthread"])
SUITES["analog-p4"] = (*SUITES["analog"][:4], ["-DCONFIG_IDF_TARGET_ESP32P4=1", "-pthread"])
SUITES["ldo"] = (["arch/riscv32/hal/ll_ldo.c"], "test_hal_ll_ldo.c", [], ["tests/host/fake_ldo", KERNEL + "include"], [])
SUITES["rtc-intr"] = ([HAL + "ll_rtc_intr.c", HAL + "ll_intr.h"], "test_hal_ll_rtc_intr.c", [],
                      ["tests/host/fake_rtcintr", "tests/host/fake_intr", KERNEL + "include"], ["-pthread"])
P4 = "arch/riscv32/hal/"
SUITES["dsi"] = ([P4 + f for f in ("hal_dsi_display.c", "ll_ppa.c", "ll_ppa.h", "ll_ppa_fit.h", "ll_dma2d.h", "ll_dsi_timing.h")],
                 "test_hal_ll_dsi.c", [], ["tests/host/fake_dsi", KERNEL + "include"], ["-fno-pie", "-no-pie"])
SUITES["intr-p4"] = (*SUITES["intr"][:4], SUITES["intr"][4][1:])
SUITES["intr-c3"] = (*SUITES["intr"][:4], ["-DFAKE_ONE_CORE=1", *SUITES["intr"][4][1:]])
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
    ("a line of the watchdog is given away on one core", "intr-c3", "ll_intr.c",
     "ESP_CPU_INTR_DESC_FLAG_RESVD | ESP_CPU_INTR_DESC_FLAG_SPECIAL", "ESP_CPU_INTR_DESC_FLAG_SPECIAL"),
    ("a handler that leaves stays on the line of one core", "intr-c3", "ll_intr.c", "        before->next = r->next;\n", ""),
    ("nobody waits for a handler that is leaving", "intr", "ll_intr.c",
     "    while (esp_cpu_get_core_id() != core && (__atomic_load_n(&s_running[core], __ATOMIC_RELAXED) & BIT_OF(line))) {",
     "    while (0) {"),
    ("a line does not say that it runs", "intr", "ll_intr.c", "before | BIT_OF(r->line)", "before"),
    ("a nested handler clears the word", "intr", "ll_intr.c", "    __atomic_store_n(running, before, __ATOMIC_RELAXED);", "    __atomic_store_n(running, 0, __ATOMIC_RELAXED);"),
    ("a source is cut under another handler", "intr", "ll_intr.c", "r->used && !r->off && r->source == gone->source", "0"),
    ("a line shares during a write what may not run", "intr", "ll_intr.c", " || l->iram != w->iram", ""),
    ("a line stays silenced after its handler left", "intr", "ll_intr.c", "        s_flash[core] &= ~BIT_OF(line);\n", "        (void)0;\n"),
    ("a line that was off comes back on after a write", "intr", "ll_intr.c", "esp_cpu_intr_get_enabled_mask() & s_flash[core]", "s_flash[core]"),
    ("a line taken by its number is given away", "intr", "ll_intr.c", "!line_find(w->core, line) && esp_cpu_intr_has_handler(line)", "0"),
    ("a source gets a second line", "intr", "ll_intr.c", "        if (line_has(l, w->source)) {", "        if (0) {"),
    ("the status bits are not looked at", "intr", "ll_intr.c", "!r->filter || !f->status || (*f->status & f->mask)", "f != 0"),
    ("a record without room gets status bits", "intr", "ll_intr.c", "(first->filter || !filter)", "1"),
    ("a group runs on two cores", "intr", "ll_intr.c", "l->core != w.core && group &&", "0 && group &&"),
    ("a line used again keeps its old level", "intr-p4", "ll_intr.c", "        first->level = (uint16_t)level;\n", ""),
    ("a line of the vector table is given away", "intr-p4", "ll_intr.c", "&_interrupt_handler)\n            lines |= BIT_OF(n);\n", "&_interrupt_handler)\n            (void)0;\n"),
    ("the last user leaves the clock on", "gates", "ll_gates.c", "return --s_users[block] == 0;", "return --s_users[block] > 200;"),
    ("a calibration closes the WiFi's clock", "gates", "ll_gates.c",
     "    if (first_in(PERIPH_WIFI_MODULE))\n        periph_ll_wifi_module_enable_clk_clear_rst();\n    if (first_in(PERIPH_BT", "    periph_ll_wifi_module_enable_clk_clear_rst();\n    if (first_in(PERIPH_BT"),
    ("the lock is given back too early", "gates", "ll_gates.c", "    ll_gates_enter();\n    return s_users[block];", "    ll_gates_enter();\n    ll_gates_exit();\n    return s_users[block];"),
    ("a transfer on the bus with its clock off", "analog-p4", "ll_analog.c", "    ANALOG_CLOCK_ENABLE();\n", ""),
    ("the bus is given back before the transfer", "analog", "ll_analog.c",
     "    bus_take();\n    uint8_t value = _regi2c_impl_read(block, host, reg);", "    bus_take();\n    bus_give();\n    uint8_t value = _regi2c_impl_read(block, host, reg);"),
    ("the last user leaves the SAR on", "analog", "ll_analog.c", "if (--s_sar_users == 0)", "if (--s_sar_users > 200)"),
    ("a wake-up forgets who had the SAR", "analog", "ll_analog.c", "s_sar_users ? SAR_CTRL_LL_POWER_ON : SAR_POWER_START", "SAR_POWER_START"),
    ("the ESP32's SAR starts off", "analog-esp32", "ll_analog.c", "#define SAR_POWER_START SAR_CTRL_LL_POWER_ON", "#define SAR_POWER_START SAR_CTRL_LL_POWER_FSM"),
    ("the ESP32's radio does not wait for ADC2", "analog-esp32", "ll_analog.c",
     "    while (__wrap_adc_lock_try_acquire(ADC_UNIT_2) != ESP_OK)\n        osal_delay_ms(UNIT_WAIT_MS);\n", "    (void)UNIT_WAIT_MS;\n"),
    ("one lock for the two ADC units", "analog", "ll_analog.c", "__atomic_test_and_set(&s_unit_taken[unit]", "__atomic_test_and_set(&s_unit_taken[0 * unit]"),
    ("the offset codes are measured at each open", "analog", "ll_analog.c", "    if (s_offset[unit][atten])\n        return;\n", ""),
    ("both units share a channel's offset", "analog-p4", "ll_analog.c", "        s_channel_offset[unit][channel][atten] =\n", "        s_channel_offset[0][channel][atten] =\n"),
    ("the temperature is read before it settles", "analog", "ll_analog.c", "    if (on_us < TSENS_SETTLE_US)\n", "    if (on_us > UINT32_MAX)\n"),
    ("a handler is freed while it runs", "rtc-intr", "ll_rtc_intr.c", "bool busy = u && u == s_running;", "bool busy = false;"),
    ("an event is cleared before its handler", "rtc-intr", "ll_rtc_intr.c",
     "    uint32_t status = REG_READ(RTC_CNTL_INT_ST_REG);\n", "    uint32_t status = REG_READ(RTC_CNTL_INT_ST_REG);\n    REG_WRITE(RTC_CNTL_INT_CLR_REG, status);\n"),
    ("a flash write cuts every event", "rtc-intr", "ll_rtc_intr.c", "REG_READ(RTC_CNTL_INT_ENA_REG) & s_keep", "0"),
    ("the other core cuts the events", "rtc-intr", "ll_rtc_intr.c",
     "        return;\n    s_cut |=", "        (void)0;\n    s_cut |="),
    ("the block comes up with what was pending", "rtc-intr", "ll_rtc_intr.c", "    REG_WRITE(RTC_CNTL_INT_CLR_REG, UINT32_MAX);\n", ""),
    ("a swap is answered by the frame before it", "dsi", "hal_dsi_display.c", "    s.asked_at = s_frames;\n", "    s.asked_at = s_frames - 1u;\n"),
    ("a swap tears the frame being sent", "dsi", "hal_dsi_display.c", "    s_next = (uint8_t)idx;\n", "    s_next = (uint8_t)idx;\n    frame_send(idx);\n"),
    ("the DMA's descriptor is not given back to it", "dsi", "hal_dsi_display.c", "    dw_gdma_ll_lli_set_block_markers(UNCACHED(item), false, true, true);", "    (void)0;"),
    ("ESP-IDF's code of the supply reaches the caller", "dsi", "hal_dsi_display.c", "esp_ldo_acquire_channel(&ldo, &s.ldo) == ESP_OK ? 0 : -EIO", "esp_ldo_acquire_channel(&ldo, &s.ldo)"),
    ("ESP-IDF's code of the frame interrupt reaches the caller", "dsi", "hal_dsi_display.c", "&s.frame_intr) == ESP_OK ? 0 : -ENOMEM", "&s.frame_intr)"),
    ("a swap copies the picture", "dsi", "hal_dsi_display.c", "    s_next = (uint8_t)idx;\n", "    s_next = (uint8_t)idx;\n    memcpy(s.fb[idx ^ 1u], s.fb[idx], s.bytes);\n"),
    ("a full FIFO is waited for without end", "dsi", "hal_dsi_display.c", "us >= FIFO_WAIT_US ||", "us >= 100u * FIFO_WAIT_US ||"),
    ("the long packet's length forgets the command", "dsi", "hal_dsi_display.c", "MIPI_DSI_DT_DCS_LONG_WRITE, (uint32_t)at)", "MIPI_DSI_DT_DCS_LONG_WRITE, (uint32_t)n)"),
    ("a stopped panel is waited for without end", "dsi", "hal_dsi_display.c", "ms == FLIP_WAIT_MS", "ms == 100 * FLIP_WAIT_MS"),
    ("the panel's refresh follows the divider", "dsi", "ll_dsi_timing.h", "    line->front = real + line->front - total;\n", ""),
    ("the lanes' PLL takes an odd factor", "dsi", "ll_dsi_timing.h", "        if (m == 0 || (m & 1u))", "        if (m == 0 || !(m & 1u))"),
    ("the erratum looks at the unturned block", "dsi", "ll_ppa_fit.h", "    const bool turned = op->quarter_turns & 1u;", "    const bool turned = false;"),
    ("a stopped engine is not reset", "dsi", "ll_ppa.c", "                   (unsigned)s_events);\n            (void)channels_reset();\n", "                   (unsigned)s_events);\n"),
    ("the first user that leaves cuts the supply", "ldo", "ll_ldo.c", "held && --s->users == 0", "held && --s->users < 200"),
    ("a memory's supply is written twice", "ldo", "ll_ldo.c", " && !(is_a_memorys(c->chan_id) && s->mv)", ""),
    ("the flash's supply takes any voltage", "ldo", "ll_ldo.c", "return mv == FLASH_MV && !adjustable;", "return !adjustable;"),
    ("a memory's supply is cut by a release", "ldo", "ll_ldo.c", " && !is_a_memorys(unit + 1)", ""),
    ("the PSRAM's supply takes any voltage", "ldo", "ll_ldo.c", "return mv == PSRAM_MV && !adjustable;", "return !adjustable;"),
    ("a change of voltage is not checked", "ldo", "ll_ldo.c", "if (!may_have(unit + 1, mv, true)) {", "if (false) {"),
    ("two users of a supply that changes", "ldo", "ll_ldo.c", "!c->flags.adjustable && !s->adjustable && ", ""),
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
