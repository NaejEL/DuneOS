"""HAL-LL-01 LL-6: the host UART test (tests/host/test_hal_ll_uart.c) must catch a broken hal_uart.c.

Each mutation breaks one rule the way in over the serial line depends on (the console is never
reset, bytes in flight keep their rate, a baud change loses nothing, a flood recovers, a write is
never cut by another, a read is bounded in time...). The mutated copy of the shipped file is built
into the same test and the test must fail: a mutation that passes means the test is blind there.
"""
import concurrent.futures
import pathlib
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
SHIPPED = ROOT / "arch" / "xtensa_esp32s3" / "hal" / "hal_uart.c"

# name: (text in hal_uart.c, replacement)
MUTATIONS = {
    "isr_never_clears_status": ("        uart_ll_clr_intsts_mask(h->hw, st & ~UART_INTR_RXFIFO_FULL);\n", "        (void)st;\n"),
    "isr_clears_after_the_emptying": ("        uart_ll_clr_intsts_mask(h->hw, st & ~UART_INTR_RXFIFO_FULL);\n\n        if (st & RX_EVENTS) {\n            osal_critical_enter_isr(&h->lock);\n            rx_fill(h);\n", "        if (st & RX_EVENTS) {\n            osal_critical_enter_isr(&h->lock);\n            rx_fill(h);\n            uart_ll_clr_intsts_mask(h->hw, st & ~UART_INTR_RXFIFO_FULL);\n"),
    "no_second_look_at_the_fifo": ("                if (!h->rx_stalled && uart_ll_get_rxfifo_len(h->hw) >= RX_FULL_THRESH)\n                    rx_fill(h);\n", ""),
    "full_cleared_before_the_emptying": ("        uart_ll_clr_intsts_mask(h->hw, st & ~UART_INTR_RXFIFO_FULL);\n\n        if (st & RX_EVENTS) {\n            osal_critical_enter_isr(&h->lock);\n            rx_fill(h);\n            osal_critical_exit_isr(&h->lock);\n            if (st & UART_INTR_RXFIFO_FULL) {\n                uart_ll_clr_intsts_mask(h->hw, UART_INTR_RXFIFO_FULL);\n", "        uart_ll_clr_intsts_mask(h->hw, st);\n\n        if (st & RX_EVENTS) {\n            osal_critical_enter_isr(&h->lock);\n            rx_fill(h);\n            osal_critical_exit_isr(&h->lock);\n            if (st & UART_INTR_RXFIFO_FULL) {\n"),
    "unstall_clears_after_the_emptying": ("    } else if (h->rx_stalled) {\n        h->rx_stalled = false;\n", "    } else if (h->rx_stalled) {\n        h->rx_stalled = false;\n        uart_ll_clr_intsts_mask(h->hw, RX_EVENTS);\n"),
    "ring_full_never_stalls": ("h->rx_stalled = true;", "h->rx_stalled = false;"),
    "console_port_is_reset": ("    if (h->console) {\n        soc_module_clk_t old;", "    if (false) {\n        soc_module_clk_t old;"),
    "no_drain_before_the_divider_moves": ("        (void)tx_idle_wait(h, TAKEOVER_DRAIN_MS);", "        (void)0;"),
    "write_without_the_lock": ("    (void)osal_mutex_lock(h->tx_lock);\n    tx_put(h, buf, len);", "    tx_put(h, buf, len);"),
    "console_line_ends_in_lf": ('#define CONSOLE_NL "\\r\\n"', '#define CONSOLE_NL "\\n"'),
    "read_wait_too_short": ("#define RX_WAIT_MS          100u", "#define RX_WAIT_MS          10u"),
    "configure_resets_the_fifo": ("    if (ok) {\n        uart_ll_set_data_bit_num", "    if (ok) {\n        uart_ll_rxfifo_rst(h->hw);\n        uart_ll_set_data_bit_num"),
    "drain_never_gives_up": ("        if (osal_uptime_ms() - start >= timeout_ms)\n            return -ETIMEDOUT;", "        if (osal_uptime_ms() - start >= timeout_ms && !start)\n            return -ETIMEDOUT;"),
    "stale_fifo_kept_at_init": ("    uart_ll_rxfifo_rst(hw);\n    uart_ll_set_rx_tout", "    uart_ll_set_rx_tout"),
    "full_threshold_back_to_idf": ("#define RX_FULL_THRESH      64u", "#define RX_FULL_THRESH      120u"),
    "flush_keeps_the_ring": ("    h->rx_head = 0;\n    h->rx_cnt = 0;\n", ""),
    "sink_survives_deinit": ("        __atomic_store_n(&s_console, NULL, __ATOMIC_RELEASE);\n        /* Tasks already", "        /* Tasks already"),
    "sink_without_use_as_console": ("if (cfg->use_as_console && h->console)", "if (h->console)"),
    "every_port_is_the_console": ("h->console = cfg->port == CONFIG_ESP_CONSOLE_UART_NUM;", "h->console = true;"),
    'isr_never_masks_txempty': ('            uart_ll_disable_intr_mask(h->hw, UART_INTR_TXFIFO_EMPTY);\n            osal_critical_exit_isr', '            osal_critical_exit_isr'),
    'tx_wait_never_enables_irq': ('    uart_ll_ena_intr_mask(h->hw, UART_INTR_TXFIFO_EMPTY);\n', ''),
    'pop_never_unstalls': ('        if (h->rx_stalled)\n            rx_fill(h);\n', ''),
    'ovf_no_fifo_reset': ('            uart_ll_rxfifo_rst(h->hw);\n            osal_critical_exit_isr', '            osal_critical_exit_isr'),
    'ovf_not_enabled': ('(RX_EVENTS | UART_INTR_RXFIFO_OVF)', '(RX_EVENTS)'),
    'tx_ignores_room': ('uint32_t n = len < room ? (uint32_t)len : room;\n            uart_ll_write', 'uint32_t n = (uint32_t)len;\n            uart_ll_write'),
    'drain_lies': ('    int rc = tx_idle_wait(h, spent < timeout_ms ? timeout_ms - spent : 0);', '    int rc = 0; (void)spent;'),
    'drain_ignores_lock_wait': ('spent < timeout_ms ? timeout_ms - spent : 0', 'timeout_ms + 0*spent'),
    'idle_not_confirmed': ('    esp_rom_delay_us(2);\n    return uart_ll_is_tx_idle(h->hw);', '    return true;'),
    'tout_irq_off': ('(UART_INTR_RXFIFO_FULL | UART_INTR_RXFIFO_TOUT)\n', '(UART_INTR_RXFIFO_FULL)\n'),
    'odd_is_even': ('parity = UART_PARITY_ODD;', 'parity = UART_PARITY_EVEN;'),
    'data_bits_ignored': ('uart_ll_set_data_bit_num(h->hw, k_bits[line->data_bits]);', '(void)k_bits;'),
    'isr_gives_no_data': ('(void)osal_sem_give_from_isr(h->rx_data, &w);', '(void)w;'),
    'more_not_given': ('    if (more)\n        (void)osal_sem_give(h->rx_data);', '    (void)more;'),
    'read_ignores_spurious_wake': ('                if (n)\n                    break;\n            }', '                break;\n            }'),
    'error_path_leaves_irq': ('        (void)ll_intr_free(h->intr);\n', ''),
    'console_hz_exact': ('baud_apply(hw, ll_clk_src_hz(src, false), cfg->baud_rate)', 'baud_apply(hw, ll_clk_src_hz(src, false) / 2, cfg->baud_rate)'),
    'configure_wrong_clock': ('uint32_t hz = ll_clk_src_hz((int)src, false);', 'uint32_t hz = 2 * ll_clk_src_hz((int)src, false);'),
    'takeover_flag_no_mask_irqs': ('    uart_ll_disable_intr_mask(hw, UART_LL_INTR_MASK);\n    uart_ll_clr_intsts_mask(hw, UART_LL_INTR_MASK);\n\n', ''),
    'sclk_never_set': ('        uart_ll_set_sclk(hw, (soc_module_clk_t)src);', '        (void)hw;'),
    'partial_stage_lost': ('    if (used)\n        tx_put(h, stage, used);\n', ''),
    'long_line_stage': ('            tx_put(h, stage, used);\n            used = 0;', '            used = 0;'),
    'cr_not_converted': ("b[out++] = c == '\\r' ? '\\n' : c;", 'b[out++] = c;'),
    'nonblock_ignored': ('        if (nonblock) {\n', '        if (nonblock && len == 0) {\n'),
    'block_returns_zero': ('        (void)osal_sem_take(h->rx_data, RX_WAIT_MS);\n        if (__atomic', '        if (osal_sem_take(h->rx_data, RX_WAIT_MS) != 0) return 0;\n        if (__atomic'),
    'wait_eats_the_wake': ('            (void)osal_sem_give(h->rx_data);\n            rc = 1;', '            rc = 1;'),
    'wait_never_times_out': ('        if (waited >= timeout_ms) {\n            rc = 0;', '        if (waited >= timeout_ms && !start) {\n            rc = 0;'),
    'wait_lies': ('        if (have) {\n', '        if (have || timeout_ms) {\n'),
    'console_read_ignores_close': ('        (void)osal_sem_take(h->rx_data, RX_WAIT_MS);\n        if (__atomic_load_n(&s_console, __ATOMIC_ACQUIRE) != h) {\n', '        (void)osal_sem_take(h->rx_data, RX_WAIT_MS);\n        if (0) {\n'),
    'console_wait_ignores_close': ('(void)osal_sem_take(h->rx_data, timeout_ms - waited < RX_WAIT_MS ? timeout_ms - waited : RX_WAIT_MS);\n        if (counted && __atomic_load_n(&s_console, __ATOMIC_ACQUIRE) != h) {\n', '(void)osal_sem_take(h->rx_data, timeout_ms - waited < RX_WAIT_MS ? timeout_ms - waited : RX_WAIT_MS);\n        if (0) {\n'),
    'deinit_does_not_wait_for_console_callers': ('while (__atomic_load_n(&s_console_users, __ATOMIC_ACQUIRE) != 0)\n            osal_delay_ms(1);', 'while (0)\n            osal_delay_ms(1);'),
    'console_enter_counts_nobody': ('    __atomic_add_fetch(&s_console_users, 1, __ATOMIC_ACQ_REL);\n', ''),
    'failed_takeover_keeps_new_rate': ('(void)baud_apply(h->hw, ll_clk_src_hz(h->old_src, false), h->old_baud);', '(void)0;'),
    'failed_takeover_keeps_new_clock': ('uart_ll_set_sclk(h->hw, (soc_module_clk_t)h->old_src);', '(void)0;'),
    'restore_after_success_too': ('if (h->old_baud && !h->intr_up_ok)', 'if (h->old_baud)'),
    'pads_before_interrupt': ('        pins_release(h);\n        LL_PERIPH', '        (void)pins_release;\n        LL_PERIPH'),
    'console_pads_released': ('    if (h->console) {\n        if (h->old_baud', '    if (h->console) {\n        pins_release(h);\n        if (h->old_baud'),
    'zero_len_read_blocks': ('    if (len == 0) {\n        rc = 0;\n        goto out;\n    }\n', '    if (len == 0 && nonblock) {\n        rc = 0;\n        goto out;\n    }\n'),
    'take_leaves_itself_counted': ('    int n = (int)ring_pop(h, buf, len);\n    if (counted)\n        console_leave();', '    int n = (int)ring_pop(h, buf, len);\n    (void)counted;'),
    'wait_leaves_itself_counted': ('    if (counted)\n        console_leave();\n    return rc;', '    return rc;'),
    'wait_refuses_a_port_that_is_not_the_console': ('    bool counted = serves_console(h);\n    int rc;', '    bool counted = serves_console(h);\n    if (!counted) return -1;\n    int rc;'),
    'take_refuses_a_port_that_is_not_the_console': ('    bool counted = serves_console(h);\n    int n =', '    bool counted = serves_console(h);\n    if (!counted) return 0;\n    int n ='),
    'take_serves_the_console_for_any_handle': ('    bool counted = serves_console(h);\n    int n = (int)ring_pop(h, buf, len);', '    bool counted = serves_console(h);\n    int n = (int)ring_pop(__atomic_load_n(&s_console, __ATOMIC_ACQUIRE) ? __atomic_load_n(&s_console, __ATOMIC_ACQUIRE) : h, buf, len);'),
}


def _build_and_run(workdir, source, timeout=25):
    workdir.mkdir(parents=True, exist_ok=True)
    (workdir / "hal_uart_under_test.c").write_text(source)
    exe = workdir / "t"
    cc = subprocess.run(
        ["gcc", "-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
         "-D_POSIX_C_SOURCE=200809L", "-pthread", f"-I{HOST / 'stubs_uart_ll'}", f"-I{workdir}",
         f"-I{ROOT / 'arch' / 'xtensa_esp32s3' / 'hal'}", f"-I{ROOT / 'kernel' / 'duneos_kernel' / 'include'}", f"-I{HOST}",
         str(HOST / "test_hal_ll_uart.c"),
         str(ROOT / "kernel" / "duneos_kernel" / "src" / "osal_pthread.c"), "-o", str(exe)],
        capture_output=True, text=True)
    if cc.returncode != 0:
        return "build", cc.stderr[-600:]
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return "hang", ""
    return ("pass" if run.returncode == 0 else "fail"), run.stderr[-300:]


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("uart_mut")
    text = SHIPPED.read_text()
    jobs = {}
    for name, (old, new) in MUTATIONS.items():
        assert text.count(old) == 1, f"{name}: the mutated text is not in hal_uart.c exactly once"
        jobs[name] = text.replace(old, new)
    out = {"baseline": _build_and_run(base / "baseline", text)}
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        futures = {n: pool.submit(_build_and_run, base / n, s) for n, s in jobs.items()}
        out.update({n: f.result() for n, f in futures.items()})
    return out


def test_the_shipped_file_passes_the_host_test(results):
    assert results["baseline"][0] == "pass", results["baseline"][1]


@pytest.mark.parametrize("name", sorted(MUTATIONS))
def test_a_broken_hal_uart_is_caught(results, name):
    verdict, detail = results[name]
    assert verdict in ("fail", "hang"), f"{name} was not caught ({verdict}): {detail}"
