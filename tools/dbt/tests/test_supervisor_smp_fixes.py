"""The five two-core fixes of supervisor.c, each proven on a copy with the defect put back.

supervisor.c cannot be built on the host, so these read its text from the git index
(LEG-38): a mailbox send stays inside the slot lock, the slot list head is published with
release and read with acquire, every core past the first gets the exception handlers, and no
launch takes a slot whose previous stack is still to be freed.
The arena lock itself is driven by tests/host/test_app_arena.c.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SUPERVISOR = "kernel/duneos_kernel/src/supervisor.c"


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _function(text: str, signature: str) -> str:
    start = text.index(signature)
    end = text.index("\n}\n", start)
    return text[start:end]


def send_is_locked(text: str) -> bool:
    body = _function(text, "int duneos_send(")
    return bool(re.search(r"osal_queue_send\(dst->mailbox[^;]*;\s*sv_unlock\(\);", body))


def head_is_ordered(text: str) -> bool:
    stores = re.findall(r"^\s+s_slot_head\s*=[^=]", text, re.M)
    raw_reads = re.findall(r"for \([^;]*= s_slot_head;", text)
    return (not stores and not raw_reads
            and "__atomic_store_n(&s_slot_head, s, __ATOMIC_RELEASE)" in text
            and "__atomic_load_n(&s_slot_head, __ATOMIC_ACQUIRE)" in text)


def other_cores_covered(text: str) -> bool:
    body = _function(text, "static void exc_handlers_on_other_cores(void)\n{")
    init = "register_exc_handlers(NULL);\n    exc_handlers_on_other_cores();" in text
    return ("core < OSAL_NUM_CORES" in body and ".core_id    = core" in body
            and "register_exc_handlers(NULL)" in _function(text, "static void exc_core_task(void *arg)\n{")
            and init)


def test_send_keeps_the_mailbox_inside_the_lock():
    text = _show(SUPERVISOR)
    assert send_is_locked(text)
    broken = text.replace("    int rc = osal_queue_send(dst->mailbox, &msg, 0);\n    sv_unlock();",
                          "    sv_unlock();\n    int rc = osal_queue_send(dst->mailbox, &msg, 0);")
    assert broken != text and not send_is_locked(broken)


def test_slot_head_is_release_store_acquire_load():
    text = _show(SUPERVISOR)
    assert head_is_ordered(text)
    broken = text.replace("__atomic_store_n(&s_slot_head, s, __ATOMIC_RELEASE);", "s_slot_head = s;")
    assert not head_is_ordered(broken)


def test_every_core_gets_the_exception_handlers():
    text = _show(SUPERVISOR)
    assert other_cores_covered(text)
    broken = text.replace("    exc_handlers_on_other_cores();\n", "")
    assert not other_cores_covered(broken)


def test_the_arena_is_only_reached_through_its_lock():
    text = _show(SUPERVISOR)
    assert not re.search(r"multi_heap_(malloc|aligned_alloc|free|get_info)\(s_app_arena_heap", text)
    assert "s_app_arena_heap" not in text


def a_dying_slot_is_kept(text: str) -> bool:
    body = _function(text, "static void supervisor_task(void *arg)\n{")
    marks = ["duneos_slot_end(&slot->life);",
             "slot_heap_free(slot);", "duneos_supervisor_arena_free(slot->stack_mem);",
             "slot->stack_mem  = NULL;", "slot_give_back(slot);", "launch_policy_keeping(rpath"]
    at = [body.find(m) for m in marks]
    return (-1 not in at and at == sorted(at)
            and "duneos_slot_take(&s->life)" in _function(text, "static app_slot_t *slot_alloc(void)\n{"))


def test_no_launch_takes_a_slot_that_still_owns_a_stack():
    text = _show(SUPERVISOR)
    assert a_dying_slot_is_kept(text)
    give = "        slot_give_back(slot);\n\n        /* Only now"
    early = text.replace(give, "\n        /* Only now").replace(
        "        duneos_slot_end(&slot->life);\n", "        duneos_slot_end(&slot->life);\n        slot_give_back(slot);\n")
    assert give in text and not a_dying_slot_is_kept(early)
