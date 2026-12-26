"""The host tests of the WiFi adapter must fail on a broken adapter: one seeded fault per case."""

import concurrent.futures
import pathlib
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / "tests" / "host"
HAL = ROOT / "arch" / "xtensa_esp32s3" / "hal"

OSI = ("wifi_blob_osal.c", "test_wifi_blob_osi.c",
       "osal_mem_alloc osal_mem_calloc osal_mem_free osal_queue_create osal_utimer_create osal_queue_send_from_isr")
EVENTS = ("wifi_blob_events.c", "test_wifi_blob_events.c", "osal_task_create osal_queue_create")

# name: (suite, text of the shipped file, replacement)
FAULTS = {
    "success_is_zero": (OSI, "    return osal_sem_take(sem, osal_ticks_to_ms(ticks)) == 0;", "    return osal_sem_take(sem, osal_ticks_to_ms(ticks));"),
    "wake_written_always": (OSI, "if (switch_now && woken) *(int32_t *)woken = 1;", "if (woken) *(int32_t *)woken = switch_now;"),
    "wake_lost": (OSI, "if (switch_now && woken) *(int32_t *)woken = 1;", "(void)woken;"),
    "front_goes_to_the_back": (OSI, "return osal_queue_send_front(queue, item,", "return osal_queue_send(queue, item,"),
    "radio_queue_leaks_its_record": (OSI, "    if (!q->handle) {\n        osal_mem_free(q);", "    if (!q->handle) {"),
    "repeat_ignored": (OSI, "if (repeat) osal_utimer_start_periodic", "if (repeat && !us) osal_utimer_start_periodic"),
    "unset_timer_trusted": (OSI, "return t->expire == TIMER_SET ? t->arg : NULL;", "return t->arg;"),
    "timer_done_twice": (OSI, "    t->expire = 0;\n    t->arg    = NULL;\n", ""),
    "end_waits_its_turn": (EVENTS, "osal_queue_send_front(s_queue, &end,", "osal_queue_send(s_queue, &end,"),
    "down_does_not_wait": (EVENTS, "    osal_sem_take(s_ended, OSAL_WAIT_FOREVER);\n", ""),
    "failed_start_keeps_the_task": (EVENTS, "    s_queue = NULL;\n    s_ended = NULL;\n    s_task  = NULL;\n    return -ENOMEM;", "    s_task = (osal_task_t)1;\n    return -ENOMEM;"),
    "reason_dropped": (EVENTS, ".reason = (uint8_t)reason };", ".reason = 0 };\n    (void)reason;"),
}


def verdict(workdir, suite, source):
    name, test, wraps = suite
    workdir.mkdir(parents=True, exist_ok=True)
    (workdir / name).write_text(source)
    exe = workdir / "t"
    cc = subprocess.run(["gcc", "-std=gnu17", "-O1", "-g", "-w", "-D_GNU_SOURCE", "-pthread", "-DIRAM_ATTR=",
                         f"-I{ROOT / 'kernel/duneos_kernel/include'}", f"-I{HAL}", f"-I{HOST}", str(HOST / test),
                         str(workdir / name), str(ROOT / "kernel/duneos_kernel/src/osal_pthread.c"),
                         "-Wl," + ",".join(f"--wrap={w}" for w in wraps.split()), "-o", str(exe)],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return "build", cc.stderr[-600:]
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=40)
    except subprocess.TimeoutExpired:
        return "hang", ""
    return ("pass" if run.returncode == 0 else "fail"), run.stderr[-300:]


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    base = tmp_path_factory.mktemp("wifi_blob")
    jobs = {f"shipped {s[0]}": (s, (HAL / s[0]).read_text()) for s in (OSI, EVENTS)}
    for name, (suite, old, new) in FAULTS.items():
        text = (HAL / suite[0]).read_text()
        assert text.count(old) == 1, f"{name}: the text to break is not in {suite[0]} exactly once"
        jobs[name] = (suite, text.replace(old, new))
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        futures = {n: pool.submit(verdict, base / n.replace(" ", "_"), *job) for n, job in jobs.items()}
        return {n: f.result() for n, f in futures.items()}


def test_the_shipped_files_pass(results):
    assert {n: r for n, r in results.items() if n.startswith("shipped") and r[0] != "pass"} == {}


@pytest.mark.parametrize("name", sorted(FAULTS))
def test_a_seeded_fault_is_caught(results, name):
    assert results[name][0] in ("fail", "hang"), results[name]
