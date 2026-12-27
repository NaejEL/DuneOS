"""The stop sequence of a task (OSAL clause C20), each part proven on a copy without it.

supervisor.c and the ESP-IDF backend cannot be built on the host, so their text is read
from the git index (LEG-38). The pthread backend's wait is also driven by the conformance
suite; the pure claim logic by tests/host/test_thread_reg.c.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SUPERVISOR = "kernel/duneos_kernel/src/supervisor.c"
FREERTOS = "kernel/duneos_kernel/src/osal_freertos.c"
PTHREAD = "kernel/duneos_kernel/src/osal_pthread.c"
PORT = "kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_freertos_port.h"


def _show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


def app_stop_is_checked_twice_and_resumed(text):
    body = text
    start = body.index("        osal_task_suspend(msg.task);\n")
    end = body.index("osal_task_delete(msg.task);", start)
    seg = body[start:end]
    return bool(re.search(
        r"osal_task_suspend\(msg\.task\);\s*if \(gated && !forced_exit_commit\(slot, msg\.end\)\) \{"
        r"\s*osal_task_resume\(msg\.task\);", seg))


def app_has_the_early_check(text):
    start = text.index("const bool gated  = duneos_supervisor_force_is_gated(msg.end)")
    end = text.index("osal_task_suspend(msg.task);", start)
    return "forced_exit_commit(slot, msg.end)" in text[start:end]


def thread_stop_is_checked_and_resumed(text):
    start = text.index("osal_task_suspend((osal_task_t)victim);")
    end = text.index("osal_task_delete((osal_task_t)victim);", start)
    seg = text[start:end]
    return bool(re.search(
        r"duneos_thread_reg_commit_victim\(v\);.*?if \(!commit\) \{\s*osal_task_resume\("
        r"\(osal_task_t\)victim\);.*?continue;", seg, re.S))


def reaper_frees_a_stranded_record(text):
    start = text.index("osal_task_delete((osal_task_t)victim);")
    seg = text[start:text.index("pinmux_task_reap(victim);", start)]
    return ("duneos_thread_reg_stranded(&s_thr_reg, slot, gen, victim)" in seg
            and "duneos_thread_reg_remove(&s_thr_reg, stranded)" in seg
            and "thread_owner_free(" in seg)


def claimed_thread_waits_before_unlinking(text):
    body = _function(text, "static void thread_owner_free(thread_owner_t *o)\n{")
    wait = body.find("thread_wait_while_claimed(o, false)")
    return 0 <= wait < body.find("duneos_thread_reg_remove(")


def claimed_thread_waits_before_leaving(text):
    body = _function(text, "static void thread_exit_point(pthread_mutex_t *release)\n{")
    wait = body.find("thread_wait_while_claimed((thread_owner_t *)o, true)")
    return 0 <= wait < body.find("pthread_detach(")


def esp_backend_settles_the_stop(freertos, port):
    suspend = _function(freertos, "void osal_task_suspend(osal_task_t handle)\n{")
    settle = _function(port, "static inline void osal_port_task_settle_suspended(TaskHandle_t h)\n{")
    return ("OSAL_PORT_TASK_SETTLE_SUSPENDED((TaskHandle_t)handle)" in suspend
            and "osal_port_task_runs_elsewhere(h)" in settle
            and "eTaskGetState(h) == eSuspended" in settle
            and settle.index("eTaskGetState(h)") < settle.index("vTaskSuspend(h)")
            and "OSAL_PORT_SETTLE_ROUNDS" in settle)


def host_backend_waits_until_off(pthread):
    body = _function(pthread, "void osal_task_suspend(osal_task_t handle)\n{")
    return "while (!__atomic_load_n(&t->off, __ATOMIC_SEQ_CST))" in body


def test_the_app_stop_is_checked_before_and_after_and_resumed_on_refusal():
    text = _show(SUPERVISOR)
    assert app_has_the_early_check(text) and app_stop_is_checked_twice_and_resumed(text)
    second = ("        if (gated && !forced_exit_commit(slot, msg.end)) {\n"
              "            osal_task_resume(msg.task);\n")
    assert second in text
    assert not app_stop_is_checked_twice_and_resumed(text.replace(second, "        if (0) {\n            osal_task_resume(msg.task);\n"))
    assert not app_stop_is_checked_twice_and_resumed(text.replace(second, "        if (gated && !forced_exit_commit(slot, msg.end)) {\n", 1))


def test_the_thread_stop_is_checked_and_resumed_on_refusal():
    text = _show(SUPERVISOR)
    assert thread_stop_is_checked_and_resumed(text)
    assert not thread_stop_is_checked_and_resumed(
        text.replace("osal_task_resume((osal_task_t)victim);", "(void)victim;", 1))
    assert not thread_stop_is_checked_and_resumed(
        text.replace("duneos_thread_reg_commit_victim(v);", "true;", 1))


def test_a_claimed_thread_waits_on_its_own_exit_paths():
    text = _show(SUPERVISOR)
    assert claimed_thread_waits_before_unlinking(text)
    assert claimed_thread_waits_before_leaving(text)
    assert not claimed_thread_waits_before_unlinking(
        text.replace("        thread_wait_while_claimed(o, false);\n", "", 1))
    assert not claimed_thread_waits_before_leaving(
        text.replace("thread_wait_while_claimed((thread_owner_t *)o, true);", "", 1))


def test_each_backend_returns_from_a_stop_only_once_the_task_is_off_every_core():
    freertos, port, pthread = _show(FREERTOS), _show(PORT), _show(PTHREAD)
    assert esp_backend_settles_the_stop(freertos, port)
    assert host_backend_waits_until_off(pthread)
    assert not esp_backend_settles_the_stop(
        freertos.replace("OSAL_PORT_TASK_SETTLE_SUSPENDED((TaskHandle_t)handle);", ";"), port)
    assert not esp_backend_settles_the_stop(
        freertos, port.replace("eTaskGetState(h) == eSuspended", "1"))
    assert not esp_backend_settles_the_stop(
        freertos, port.replace("while (osal_port_task_runs_elsewhere(h)) taskYIELD();", ""))
    assert not host_backend_waits_until_off(
        pthread.replace("while (!__atomic_load_n(&t->off, __ATOMIC_SEQ_CST))", "while (0)"))


def test_the_reaper_unlinks_and_frees_a_record_the_delete_left_behind():
    text = _show(SUPERVISOR)
    assert reaper_frees_a_stranded_record(text)
    assert not reaper_frees_a_stranded_record(
        text.replace("duneos_thread_reg_stranded(&s_thr_reg, slot, gen, victim)", "NULL", 1))
    assert not reaper_frees_a_stranded_record(text.replace("thread_owner_free(\n", "(void)(\n", 1)
                                              .replace("thread_owner_free((thread_owner_t *)((char", "(void)((char", 1))


def test_the_settle_call_is_not_behind_a_macro_that_a_typo_turns_off():
    freertos, port = _show(FREERTOS), _show(PORT)
    suspend = _function(freertos, "void osal_task_suspend(osal_task_t handle)\n{")
    assert "#if OSAL_PORT_MULTICORE" in suspend and "#ifdef OSAL_PORT_TASK_SETTLE" not in suspend
    assert "_Static_assert(OSAL_PORT_SETTLE_ROUNDS > 0" in port
