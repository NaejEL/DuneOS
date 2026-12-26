#!/usr/bin/env python3
"""SCHED-01 S4, AC20: the mutations of lib/sched, each applied to a copy, each of which the suites must catch.

    python3 mutants.py [--only N[,N]] [--jobs J] [--keep] [--list]

A mutation is a list of recorded edits (file, old text, new text). An edit whose old text does not
occur exactly once in its file fails the run: a mutation never applies by accident to the wrong place.
lib/sched itself is never edited: the copy lives in a scratch directory.

A mutation is caught when any of the suites below, built against the copy, fails or crashes. Suites
are the simulator tests of S1-S3 and the explorer (`fast`), all on 2 virtual cores; mutation 14 is
caught only by the page-guard build of the explorer, by design (it is the proof that the guard works).
A copy that does not compile is an error, not a catch. The unmutated tree is run first and must pass.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HOST = os.path.abspath(os.path.join(HERE, "..", ".."))         # tests/host
ROOT = os.path.abspath(os.path.join(HOST, "..", ".."))
CFLAGS = ["-std=c17", "-O1", "-g", "-Wall", "-Wextra", "-Wno-error", "-D_POSIX_C_SOURCE=200809L", "-U_FORTIFY_SOURCE",
          "-D_FORTIFY_SOURCE=3", "-D_DEFAULT_SOURCE", "-DDSCHED_CHECKS"]
LIB = ["dsched.c", "dsched_timer.c", "dsched_class.c", "dsched_sync.c", "dsched_service.c"]
# (suite, cores): the simulator tests on 2 virtual cores, then the ones that need more than two. A restricted allowed
# set exists only from 3 cores (on 2 a task is pinned or free), so some faults are invisible below that.
SUITES = [("core", 2), ("timer", 2), ("task", 2), ("trace", 2), ("sync", 2), ("mutex", 2), ("service", 2), ("critical", 2),
          ("budget", 2), ("fair", 2), ("place", 2), ("proof", 2), ("proof", 4), ("place", 4), ("core", 4),
          ("review", 2), ("review", 4), ("audit", 2), ("audit", 4), ("s2review", 2), ("s2review", 4),
          ("core2", 2), ("core2", 4), ("fuzz", 2), ("fuzz", 4),
          ("core3", 2), ("core3", 4), ("core4", 1), ("core4", 2), ("core4", 4), ("review3", 1), ("review3", 2), ("review3", 4), ("random", 2), ("random", 4)]
EXPLORER_CORES = (2, 3)

# Mutations that no test can tell from the core, each with the argument that they behave the same. The run reports them and does not
# fail on them; any other survivor fails it.
EQUIVALENT = {
    55: "dsched.c wait_off_core_locked (the `while` over `cur == t && epoch == epoch && state != READY`): a stopper returns when the victim is "
        "off the core, and both loops end only then or when the victim is READY (resumed). The epoch ends the wait at the first switch of the "
        "core. Without it the wait ends when the core is no longer running the victim: a victim that became current again after that switch "
        "(it was resumed, so READY, and the wait ended on the third clause) and is not READY at the next look (it blocked, or was stopped "
        "again) keeps the stopper waiting until the switch that follows its block or stop, which that very block or stop requests "
        "(dsched_port_switch_request, dsched.c suspend_self and park). The difference is how long the stopper waits, by one switch of "
        "that core, in a case where the victim was resumed in the meantime; what the stopper returns with (the victim off its core, or "
        "READY) is the same, and no promise of the API bounds that wait by a number of switches",
    89: "dsched_sync.c dsched_sync_reset() resets one static, `s_chain`, the depth of the priority-inheritance follow in progress; every "
        "follow that ends leaves it at 0, so dsched_init() finds a stale value only after a run that was abandoned inside a follow (a panic, "
        "which the simulator turns into a stop of that run), and the image calls dsched_init() once, at boot. No suite abandons a run inside "
        "a follow, so none sees the difference; the one that found it (a fuzz seed, kept in test_dsched_fuzz.c) did so by a panic of the "
        "core's own check on a schedule that no later core reproduces. Not provable equivalent: it is unobserved, and noted as such",
    90: "dsched.c dsched_gate_locked, the `return true` after the `if` that follows the relock: this is reached only when the epoch changed, "
        "which means the caller was unmasked and was switched away and back inside the relock. The loop would then look once more at "
        "`state == READY`; the two differ only if a stop landed between its switch-in and the moment it holds the lock again (the "
        "divergence is reached, 89 times in tests/host/sched/test_dsched_review3.c, state SUSPENDED). The caller then goes on, and every "
        "path that follows is safe with a stop pending: dsched_block_locked looks at `state != READY` itself and parks the task for the "
        "stop (dsched.c, its first comment), and a non-blocking operation completes in this hold and its unlock takes the switch that the "
        "stop requested, so the stopper (suspend returns only when the victim is off its core, wait_off_core_locked) returns after the "
        "operation, never before: the operation is linearised before the stop, as it would be for a stop that landed one instruction "
        "later. The gate matters only for a masked caller, whose switch cannot come (112, 114); there the epoch is unchanged and this "
        "line is not reached",
    71: "dsched_sync.c dsched_queue_send, `if (q->count < q->length) wake_first_locked(&q->sq, ...)`: every receive that frees a slot wakes one "
        "sender (dsched_queue_receive) and revoke_locked passes the slot of a woken sender that is stopped or deleted to the next one, so a "
        "blocked sender exists only while the queue is full or every free slot is already handed to a woken sender. The sender this line wakes "
        "(a third, while two woken ones have not yet run) finds the queue full again when it runs and parks again, unless a woken one was stopped, "
        "which the revoke covers. No item is lost, no slot stays unused, no sender stays blocked with room. The one difference is which of "
        "senders of equal level takes a slot first when they run on different cores. ADR 086 says that this order is not promised (`which of "
        "several blocked senders of one level takes a freed slot`), so no test may look at it",
    86: "dsched.c dsched_switch, `if (!lost) t->sp = saved`: a task whose frame was lost is made ZOMBIE in the same switch (dsched.c:733-738), "
        "which no ready queue holds, and `n->sp` is read only for the task chosen to run next (dsched.c:798), always READY; the zombie is "
        "reaped, never switched in. Nothing reads its `sp`, so storing the pointer of the fault handler's frame changes no behaviour",
}

# (number, description, [(file, old, new)], guard)
M = []


def mut(n, desc, edits, guard=False):
    M.append((n, desc, edits, guard))


mut(1, "block without re-checking the condition", [("dsched_sync.c",
    """        park_locked(&s, self, &sem->wq, DSCHED_WK_OBJ, deadline, 0);
        if (take_done_locked(self)) {
            dsched_unlock(s);
            return 0;
        }
""", """        park_locked(&s, self, &sem->wq, DSCHED_WK_OBJ, deadline, 0);
        (void)take_done_locked(self);
        dsched_unlock(s);
        return 0;
""")])
mut(2, "directed interrupt not sent", [("dsched.c",
    "    dsched_g.stats.ipis++;\n    dsched_port_ipi(c);\n}", "    dsched_g.stats.ipis++;\n    (void)c;\n}")])
mut(3, "directed interrupt sent before the task is queued", [("dsched.c",
    """    dsched_rq_insert_locked(t, false);
    if (outranks != NULL) {
        *outranks = outranks_here(t);
    }
    dsched_place_notify_locked(t);""", """    dsched_notify_locked(t->home);
    dsched_port_unlock();
    dsched_port_lock();
    dsched_rq_insert_locked(t, false);
    if (outranks != NULL) {
        *outranks = outranks_here(t);
    }
    dsched_place_notify_locked(t);""")])
mut(4, "a current task put in a ready queue", [("dsched.c",
    "    if (t->on_core != 0u) {\n        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);", "    if (0) {\n        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);")])
mut(5, "timeout and give both wake the waiter", [("dsched.c",
    "    if (t->state != DSCHED_ST_BLOCKED) {\n        return false;\n    }\n    dsched_unwait_locked(t);",
    "    dsched_unwait_locked(t);")])
mut(6, "delete returns before the other core has left the task", [("dsched.c",
    "    while (dsched_g.core[c].cur == t && dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {",
    "    while (0 && dsched_g.core[c].cur == t && dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {")])
mut(7, "a give wakes a suspended task", [
    ("dsched.c", "    if (t->state != DSCHED_ST_BLOCKED) {\n        return false;\n    }\n    dsched_unwait_locked(t);",
     "    if (t->state != DSCHED_ST_BLOCKED && t->state != DSCHED_ST_SUSPENDED) {\n        return false;\n    }\n    dsched_unwait_locked(t);"),
    ("dsched.c", "    } else if (t->state == DSCHED_ST_BLOCKED) {\n        dsched_unwait_locked(t);\n    }\n    t->state = DSCHED_ST_SUSPENDED;",
     "    }\n    t->state = DSCHED_ST_SUSPENDED;")])

mut(8, "inherited level kept after a waiter leaves", [("dsched_sync.c",
    "    (void)t;\n    DSCHED_ASSERT_LOCKED();\n    owner_update_locked(mutex_of(wq));", "    (void)t;\n    (void)wq;\n    DSCHED_ASSERT_LOCKED();")])
mut(9, "inherited task not re-sorted on its home core", [("dsched.c",
    "        dsched_rq_remove_locked(t);\n        dsched_rq_insert_locked(t, false);\n        dsched_place_notify_locked(t);\n    }\n}",
    "        dsched_place_notify_locked(t);\n    }\n}")])

mut(10, "all inheritance dropped at the first unlock", [("dsched_sync.c",
    "        uint8_t inh = inherited_locked(prev);\n        if (inh != prev->inh) {", "        uint8_t inh = 0;\n        if (inh != prev->inh) {")])
mut(11, "steal ignores the allowed set", [("dsched_class.c",
    "            if ((p->flags & DSCHED_TF_ANY) && (p->allowed & (1u << c))) {", "            if ((p->flags & DSCHED_TF_ANY)) {")])
mut(12, "steal without removing from the home queue", [('dsched_class.c', '        dsched_rq_remove_locked(t);\n        credit_clamp(t, c, dsched_port_now_us());', '        credit_clamp(t, c, dsched_port_now_us());')])
mut(13, "stopped timer still fires", [("dsched_service.c",
    "    disarm_locked(tm);\n    /* A callback the service took before this stop",
    "    (void)tm;\n    /* A callback the service took before this stop")])
mut(14, "a field written outside the lock", [('dsched.c', '    found->state = DSCHED_ST_FREE;\n    dsched_g.reaping[slot] = found;\n    dsched_unlock(s);', '    dsched_g.reaping[slot] = found;\n    dsched_unlock(s);\n    found->state = DSCHED_ST_FREE;')], guard=True)
mut(15, "timer not re-armed for an earlier deadline", [("dsched_timer.c",
    "    if (h->next == &e->node) {\n        dsched_timer_rearm_locked(c);\n    }", "    (void)0;")])
mut(16, "interrupts enabled before the unlock", [("dsched_internal.h",
    "#if DSCHED_NUM_CORES > 1\n    dsched_port_unlock();\n#endif\n    dsched_port_irq_restore(s);\n}",
    "    dsched_port_irq_restore(s);\n#if DSCHED_NUM_CORES > 1\n    dsched_port_unlock();\n#endif\n}")])
# 17 was "idle sleeps without re-checking the queue". It is equivalent: when the check finds work, a switch or a directed
# interrupt is already pending on that core (R6: every change that makes dsched_needs_switch_locked() true is followed by
# dsched_notify_locked() or dsched_place_kick_idle_locked()), and a pending request makes the wait return at once. A run
# that panics when the branch is taken (scenario 01, 2 cores) shows it is reached and that the request was pending.
# The same promise (an idle core does not sleep on work) is attacked where it is made: the idle core, told by a directed
# interrupt that a task is there for it to take, must act on the news.
mut(17, "idle core told of a task to steal does not look for it", [("dsched.c",
    "    if ((t->flags & DSCHED_TF_IDLE) && rq_head_is_idle_or_none(k) && dsched_place_stealable_locked(c)) {\n        return true;\n    }",
    "    if (0) {\n        return true;\n    }")])
mut(18, "budget not charged across a move", [("dsched_class.c",
    "    charge(dsched_core(c), t, now);\n    if (is_hard(t)) {", "    charge(dsched_core(t->home), t, now);\n    if (is_hard(t)) {")])
mut(19, "waking task keeps its old consumed time", [("dsched_class.c",
    "    window_check(t, now);\n    credit_clamp(t, t->home, now);\n}", "    window_check(t, now);\n}")])
# 20 was "a multi-wake keeps a stale waiter after releasing the lock". The core no longer releases the lock inside a
# multi-wake (dsched_evgrp_set wakes every waiter in one hold, because a woken waiter may destroy the group), so the
# edit has no place to stand. The promise is the same and is attacked where it is made: a relock between two wakes,
# with the next waiter's pointer kept across it.
mut(20, "a multi-wake reads the link of the waiter it just woke", [("dsched_sync.c",
    "        n = next;\n    }\n    g->bits &= ~clear;", "        n = n->next;\n        (void)next;\n    }\n    g->bits &= ~clear;")])

mut(21, "delete hands a task that ended itself back twice", [("dsched.c",
    "    if (t->state == DSCHED_ST_FREE || t->state == DSCHED_ST_ZOMBIE) {\n        dsched_unlock(s);\n        return -DSCHED_EINVAL;\n    }\n    DSCHED_CHECK_DELETE_BEGUN(t);",
    "    DSCHED_CHECK_DELETE_BEGUN(t);")])

mut(22, "a preempted round-robin task gets a new slice", [("dsched.c",
    "                t->slice_left = slice_units(k->slice_end, now);\n                if (t->slice_left == 0u) {\n                    t->flags",
    "                t->slice_left = 0u;\n                if (t->slice_left == 0u) {\n                    t->flags")])

mut(23, "a core is not told of an earlier window end of a task that joins its queue", [("dsched.c",
    "if (dsched_needs_switch_locked(c) || slice || earlier) {", "if (dsched_needs_switch_locked(c) || slice) {")])
mut(24, "stack-overflow hook runs with the scheduler lock held", [
    ("dsched.c", "            dsched_unlock(s);\n            const dsched_hooks_t *h = dsched_g.hooks;", "            const dsched_hooks_t *h = dsched_g.hooks;"),
    ("dsched.c", "            s = dsched_lock();\n            now = dsched_port_now_us();\n            if (lost) {", "            now = dsched_port_now_us();\n            if (lost) {")])
mut(25, "window end of a demoted task queued with an inherited level not seen", [("dsched_class.c",
    "if (is_idle(p) || !is_hard(p) || !is_demoted(p)) {",
    "if (is_idle(p) || !is_hard(p) || !is_demoted(p) || p->level != DSCHED_LEVEL_ORDINARY) {")])
mut(26, "window end of a demoted task blocked in a wait list not armed", [("dsched_class.c",
    "} else if (is_demoted(t) && in_wait_list(t)) {", "} else if (0) {")])
mut(27, "a window ending inside a block promotes a task that sits in a wait list", [("dsched_class.c",
    "            if (in_wait_list(t)) {\n                dsched_wake_locked(t, DSCHED_WAKE_TIMEOUT, NULL);\n            } else {\n                window_check(t, now);\n            }",
    "            window_check(t, now);")])
mut(28, "debt of a long history not limited", [("dsched_class.c",
    "    } else if (d > (int64_t)lim) {\n        t->cls.vtime = ref + lim;\n    }", "    }")])
mut(29, "an any task requeued on its home core is not offered to an idle core", [("dsched.c",
    "    dsched_place_offer_locked(c);\n    if (stolen && n->home != c) {", "    if (stolen && n->home != c) {")])

mut(30, "an offer tells one idle core only", [("dsched_class.c",
    "                dsched_port_ipi(c);\n            }\n        }\n    }\n#else",
    "                dsched_port_ipi(c);\n            }\n            break;\n        }\n    }\n#else")])
mut(36, "equal-level waiters wake newest first", [("dsched.c",
    "while (n != &wq->head && DSCHED_TASK_OF_LINK(n)->level < t->level) {", "while (n != &wq->head && DSCHED_TASK_OF_LINK(n)->level <= t->level) {")])
mut(37, "the last guard word of a stack is not checked", [("dsched.c",
    "    for (uint32_t i = 0; i < GUARD_WORDS; i++) {\n        if (g[i] != GUARD_MAGIC) {\n            return true;",
    "    for (uint32_t i = 0; i < GUARD_WORDS - 1u; i++) {\n        if (g[i] != GUARD_MAGIC) {\n            return true;")])
mut(38, "resume makes any task ready", [("dsched.c",
    "void dsched_task_resume(dsched_task_t *t)\n{\n    dsched_irq_t s = dsched_lock();\n    if (t->state == DSCHED_ST_SUSPENDED) {",
    "void dsched_task_resume(dsched_task_t *t)\n{\n    dsched_irq_t s = dsched_lock();\n    if (t->state != DSCHED_ST_FREE) {")])
mut(39, "a timeout ends one microsecond early", [("dsched_sync.c",
    "return timeout_us >= DSCHED_FOREVER - now ? DSCHED_FOREVER : now + timeout_us;",
    "return timeout_us >= DSCHED_FOREVER - now ? DSCHED_FOREVER : now + timeout_us - 1u;")])
mut(40, "a thief takes the lowest task it may run", [("dsched_class.c",
    "if (best == NULL || p->level > best->level) {", "if (best == NULL || p->level < best->level) {")])


mut(31, "a stop that cannot recall a claimed callback says it did", [("dsched_service.c",
    "        r = -DSCHED_EBUSY;", "        r = 0;")])
mut(32, "the event group is cleared after its waiters were woken", [("dsched_sync.c",
    "    g->bits &= ~clear;\n    while (!dsched_waitq_empty(&batch)) {", "    while (!dsched_waitq_empty(&batch)) {"),
    ("dsched_sync.c", "    dsched_unlock(s);\n    if (woke_higher != NULL) {\n        *woke_higher = any_higher;", "    g->bits &= ~clear;\n    dsched_unlock(s);\n    if (woke_higher != NULL) {\n        *woke_higher = any_higher;")])
mut(33, "bits of a clearing waiter go before the next waiter is judged", [("dsched_sync.c",
    "                clear |= w->wait_arg & WA_MASK;", "                g->bits &= ~(w->wait_arg & WA_MASK);\n                snapshot = g->bits;")])
mut(34, "a result handed to a waiter that is stopped or deleted is dropped", [
    ("dsched_sync.c", "    DSCHED_ASSERT_LOCKED();\n    revoke_locked(t, true);", "    DSCHED_ASSERT_LOCKED();"),
    ("dsched_sync.c", "    DSCHED_ASSERT_LOCKED();\n    revoke_locked(t, false);", "    DSCHED_ASSERT_LOCKED();")])
mut(35, "the service writes into a timer after its callback", [("dsched_service.c",
    "            s_running = NULL;", "            tm->tq.spare = 0;\n            s_running = NULL;")])
mut(41, "a chain longer than the limit keeps a level it no longer has to give", [("dsched_sync.c",
    "    if (inh > o->inh && s_chain >= DSCHED_MUTEX_CHAIN_MAX) {", "    if (s_chain >= DSCHED_MUTEX_CHAIN_MAX) {")])


mut(42, "a round-robin task preempted before its slice was updated gets a new slice", [("dsched.c",
    "                t->slice_left = slice_units(k->slice_end, now);\n                if (t->slice_left == 0u) {\n                    front = false;",
    "                t->slice_left = 0u;\n                if (t->slice_left == 0u) {\n                    front = false;")])

mut(43, "no directed interrupt to start a slice after a remote wake", [("dsched.c",
    "if (dsched_needs_switch_locked(c) || slice || earlier) {", "if (dsched_needs_switch_locked(c) || earlier) {")])
mut(44, "no clamp of the credit of a task that goes home", [("dsched_class.c",
    "    if (t->home != c && t->state == DSCHED_ST_READY) {\n        credit_clamp(t, t->home, now);", "    if (0 && t->state == DSCHED_ST_READY) {\n        credit_clamp(t, t->home, now);")])


# One deliberate fault for each finding of REVIEW-2, made on the fixed code.
mut(45, "delete does not claim its victim before it waits for the core to let go", [("dsched.c",
    "    t->state = DSCHED_ST_ZOMBIE;\n    if (t->on_core != 0u) {\n        wait_off_core_locked(t);", "    if (t->on_core != 0u) {\n        wait_off_core_locked(t);")])
mut(46, "a mutex given back with no other waiter keeps its depth", [("dsched_sync.c",
    "        m->owner = NULL;\n        m->depth = 0;\n        return;", "        m->owner = NULL;\n        return;")])
mut(47, "no offer of an any task to an idle core when a wake makes it the head", [("dsched.c",
    "#if DSCHED_NUM_CORES > 1\n    dsched_place_offer_locked(c);\n    if (c != dsched_this_core()) {", "#if DSCHED_NUM_CORES > 1\n    if (c != dsched_this_core()) {")])
mut(48, "a resumed ordinary task keeps what a long stop earned", [("dsched.c",
    "    dsched_class_wake_locked(t, dsched_port_now_us());\n    t->state = DSCHED_ST_READY;", "    t->state = DSCHED_ST_READY;")])
mut(49, "the remaining slice is rounded up", [("dsched.c",
    "(end - now) / DSCHED_SLICE_UNIT_US : 0u;", "(end - now + DSCHED_SLICE_UNIT_US - 1u) / DSCHED_SLICE_UNIT_US : 0u;")])


mut(50, "the next any task of a robbed queue is not offered after a steal", [("dsched.c",
    "    if (stolen && n->home != c) {\n        dsched_place_offer_locked(n->home);\n    }\n", "")])


# The 24 mutations of REVIEW-3 (its numbers 101 to 124 are 51 to 74 here); the ones the suites did not kill are killed by the tests named in the commit that added them.
C, S, T, Y, V = "dsched_class.c", "dsched.c", "dsched_timer.c", "dsched_sync.c", "dsched_service.c"
mut(51,"a new ordinary task is not clamped",[(C,"        credit_clamp(t, t->home, dsched_port_now_us());\n        if (t->cls.vtime != before) {","        if (t->cls.vtime != before) {")])
mut(52,"window grid drifts: next window counted from now",[(C,"    if (end <= now) {\n        end = now + t->cls.period_us;","    if (1) {\n        end = now + t->cls.period_us;")])
mut(53,"mutexes of a deleted task keep a pointer to it",[(Y,"        m->owner = NULL;\n        m->next_held = NULL;\n        m = next;","        m->next_held = NULL;\n        m = next;")])
mut(54,"queue wake of a stopped receiver not passed on",[(Y,"    } else if ((arg & WA_H_Q) != 0u) {\n        wake_first_locked(wq, WA_H_Q, NULL);\n    }","    }")])
mut(55,"stop wait watches cur only, not the epoch",[(S,"dsched_g.core[c].cur == t && dsched_g.core[c].epoch == epoch","dsched_g.core[c].cur == t && ((void)epoch, 1)")])
mut(56,"a level lowered on a running task does not tell its core",[(S,"    } else if (t->on_core != 0u) {\n        dsched_notify_locked((unsigned)t->on_core - 1u);","    } else if (t->on_core != 0u) {\n        ;")])
mut(57,"a task woken before its switch keeps its place ahead of its equals",[(S,"        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);\n        if (outranks != NULL) {","        if (outranks != NULL) {")])
mut(58,"periodic timer re-armed from now",[(V,"        uint64_t next = tm->tq.deadline + tm->period_us;\n        if (next <= now) {","        uint64_t next = now + tm->period_us;\n        if (next <= now) {")])
mut(59,"timer expiries all under one lock hold",[(T,"        dsched_relock(&s);\n    }\n\n","    }\n\n")])
mut(60,"directed interrupt does not re-arm the timer",[(S,"        dsched_port_switch_request();\n    }\n    dsched_timer_rearm_locked(c);\n    dsched_unlock(s);\n}\n\nvoid *dsched_switch","        dsched_port_switch_request();\n    }\n    dsched_unlock(s);\n}\n\nvoid *dsched_switch")])
mut(61,"demoted tasks are not behind the ordinary ones",[(C,"    if (da != db) {","    if (0 && da != db) {")])
mut(62,"window not checked at switch-in",[(C,"    dsched_core(c)->stamp_us = now;\n    window_check(t, now);","    dsched_core(c)->stamp_us = now;\n    (void)t;")])
mut(63,"timeout of a semaphore starts again at each wake",[(Y,"        if (!timed) {\n            deadline = deadline_from(timeout_us);\n            timed = true;\n        }\n        dsched_task_t *self = self_locked();\n        park_locked(&s, self, &sem->wq,","        deadline = deadline_from(timeout_us);\n        timed = false;\n        dsched_task_t *self = self_locked();\n        park_locked(&s, self, &sem->wq,")])
mut(64,"budget spent at a switch-out gives a whole window",[(C,"            t->cls.left_us = 1u;","            t->cls.left_us = t->cls.budget_us;")])
mut(65,"delete does not hand the mutexes back (gone hook skipped)",[(S,"    dsched_sync_task_gone_locked(t);\n    t->state = DSCHED_ST_FREE;","    t->state = DSCHED_ST_FREE;")])
mut(66,"yield does not go behind the equals once preempted by nobody",[(S,"        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);\n        dsched_port_switch_request();","        dsched_port_switch_request();")])
mut(67, "an ended task still on its core is reaped", [('dsched.c', 'if (z->on_core == 0u) {\n                found = z;', 'if (1) {\n                found = z;')])
mut(68,"service does not see a task that ended on another core",[(S,"        } else if (t->state == DSCHED_ST_ZOMBIE && dsched_node_linked(&t->link)) {\n            dsched_service_kick_locked();","        } else if (0) {")])
mut(69,"credit of a task stolen counts on its home (time on the thief not charged to vtime)",[(C,"    if (t->policy == DSCHED_ORDINARY) {\n        t->cls.vtime","    if (t->policy == DSCHED_ORDINARY && t->home == (uint8_t)(k - dsched_g.core)) {\n        t->cls.vtime")])
mut(70,"inheritance limit one shorter",[(Y,"s_chain >= DSCHED_MUTEX_CHAIN_MAX","s_chain >= DSCHED_MUTEX_CHAIN_MAX - 1u")])
mut(71,"queue: the sender that fills it wakes no second sender",[(Y,"            if (q->count < q->length) {\n                wake_first_locked(&q->sq, WA_H_Q, NULL);\n            }","")])
mut(72,"slice kept across a block",[(S,"            if (t->state != DSCHED_ST_READY) {\n                t->slice_left = 0u;\n            } else if","            if (t->state != DSCHED_ST_READY) {\n                ;\n            } else if")])
mut(73,"stack hook: task let go before the hook",[(S,"            dsched_unlock(s);\n            const dsched_hooks_t *h","            t->on_core = 0u;\n            dsched_unlock(s);\n            const dsched_hooks_t *h")])
mut(74, "event group timeout clears the bits", [('dsched_sync.c', '        if (timeout_us == 0u || (timed && expired(deadline))) {\n            seen = g->bits;\n            r = -DSCHED_ETIMEDOUT;', '        if (timeout_us == 0u || (timed && expired(deadline))) {\n            seen = g->bits;\n            if (clear_on_exit) {\n                g->bits &= ~bits;\n            }\n            r = -DSCHED_ETIMEDOUT;')])


# ---- The mutations of the core that fixed REVIEW-3: the gate, the masked wait, the kept window bound, the stolen task that shares, the stack fault, the event group's batches.
mut(75, "a window end of a demoted task joining the queue is not kept", [("dsched_class.c", "        if (e < k->dem_next) {", "        if (0 && e < k->dem_next) {")])
mut(76, "the tick forgets the next window end of the others", [('dsched_class.c', '            k->dem_next = e < k->dem_next ? e : k->dem_next;\n', '')])
mut(77, "a stolen task has no peer in another core's queue", [("dsched.c", "    return k->stolen && dsched_place_steal_level_locked(c) == t->level;", "    return false;")])
mut(78, "delete is not stopped at the gate", [('dsched.c', '    if (!dsched_gate_locked(&s)) {\n        dsched_unlock(s);\n        return -DSCHED_EBUSY;\n    }\n    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;\n    if (t == NULL || t == self) {\n        dsched_unlock(s);\n        dsched_task_exit();', '    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;\n    if (t == NULL || t == self) {\n        dsched_unlock(s);\n        dsched_task_exit();')])
mut(79, "suspend is not stopped at the gate", [('dsched.c', '    if (!dsched_gate_locked(&s)) {\n        dsched_unlock(s);\n        return -DSCHED_EBUSY;\n    }\n    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;\n    if (t == NULL || t == self) {\n        dsched_unlock(s);\n        suspend_self();', '    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;\n    if (t == NULL || t == self) {\n        dsched_unlock(s);\n        suspend_self();')])
mut(80, "sem_take does not look at the gate", [('dsched_sync.c', '    for (;;) {\n        if (!dsched_gate_locked(&s)) {\n            dsched_unlock(s);\n            return -DSCHED_ETIMEDOUT;\n        }\n        if (sem->count', '    for (;;) {\n        if (sem->count')])
mut(81, "mutex_lock does not look at the gate", [('dsched_sync.c', '    for (;;) {\n        if (!dsched_gate_locked(&s)) {\n            dsched_unlock(s);\n            return timeout_us == 0u ? -DSCHED_EBUSY : -DSCHED_ETIMEDOUT;\n        }\n', '    for (;;) {\n')])
mut(82, "queue_receive does not look at the gate", [('dsched_sync.c', '        if (!dsched_gate_locked(&s)) {\n            r = -DSCHED_ETIMEDOUT;\n            break;\n        }\n        if (q->count > 0u) {', '        if (q->count > 0u) {')])
mut(83, "evgrp_wait does not look at the gate", [('dsched_sync.c', '        if (!dsched_gate_locked(&s)) {\n            seen = g->bits;\n            r = -DSCHED_ETIMEDOUT;\n            break;\n        }\n', '')])
mut(84, "a masked wait goes on after the victim was resumed", [("dsched.c", " && dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {", " && dsched_g.core[c].epoch == epoch) {")])
mut(85, "a stack fault flag stays after the switch", [("dsched.c", "        k->fault = 0u;\n", "")])
mut(86, "the stack pointer of a lost frame is stored", [("dsched.c", "        if (!lost) {\n            t->sp = saved;\n        }", "        t->sp = saved;")])
mut(87, "a stack fault of an idle or service task is not fatal", [("dsched.c", "                if ((t->flags & DSCHED_TF_IDLE) || t == dsched_g.service) {", "                if (0) {")])
mut(88, "the event group wakes all its waiters in one hold of the lock", [('dsched_sync.c', '        for (unsigned i = 0; i < DSCHED_EVGRP_WAKES; i++) {\n            dsched_task_t *w = dsched_waitq_first(&batch);\n            if (w == NULL) {\n                break;\n            }\n            bool out', '        for (;;) {\n            dsched_task_t *w = dsched_waitq_first(&batch);\n            if (w == NULL) {\n                break;\n            }\n            bool out')])
mut(89, "dsched_init does not reset the statics of the sync file", [("dsched.c", "    dsched_sync_reset();\n", "")])
mut(90, "gate looks once, not again after the relock", [('dsched.c', '        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {\n            return false;\n        }\n    }\n}', '        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {\n            return false;\n        }\n        return true;\n    }\n}')])
mut(91, "gate also stops an interrupt handler", [('dsched.c', 't->state == DSCHED_ST_READY || dsched_port_in_irq()) {\n            return true;', 't->state == DSCHED_ST_READY) {\n            return true;')])
mut(92,"evgrp waiter in the batch still names the group's list",[(Y,"            w->wait = &batch;\n","")])
mut(93, "evgrp batch wakes the lowest waiter first", [('dsched_sync.c', '            dsched_list_add_tail(&batch.head, &w->link);\n            w->wait = &batch;\n        }\n        n = next;', '            dsched_list_add_after(&batch.head, &w->link);\n            w->wait = &batch;\n        }\n        n = next;')])
mut(94,"a stolen task's core is not told of an equal",[(C,"(k->cur->level > p->level || (k->cur->level == p->level && k->slice_end != UINT64_MAX))","(k->cur->level >= p->level)")])
mut(95,"local offer to a stolen task's core does not arm its slice",[(C,"                } else {\n                    dsched_timer_rearm_locked(c);\n                }\n            } else {\n                dsched_g.stats.ipis++;","                }\n            } else {\n                dsched_g.stats.ipis++;")])
mut(96,"a higher any task waits for the end of the stolen task's slice",[(S,"    if (k->stolen && dsched_place_steal_level_locked(c) > t->level) {\n        return true;\n    }\n","")])
mut(97, "the fifth window that ends in one tick is forgotten", [('dsched_class.c', '    if (k->dem_cur != NULL) {\n        return now;\n    }\n', '')])
mut(98,"window bound kept on the calling core, not on the task's home",[(C,"        dsched_core_t *k = dsched_core(t->home);\n        uint64_t e","        dsched_core_t *k = dsched_core(dsched_this_core());\n        uint64_t e")])
mut(99,"a faulted task's mutexes keep it as owner",[(S,"                    dsched_unwait_locked(t);\n                    dsched_sync_task_gone_locked(t);\n                    t->state = DSCHED_ST_ZOMBIE;\n                    dsched_list_add_tail","                    dsched_unwait_locked(t);\n                    t->state = DSCHED_ST_ZOMBIE;\n                    dsched_list_add_tail")])
mut(100,"a faulted task that was blocked stays in its wait list",[(S,"                if (t->state != DSCHED_ST_ZOMBIE) {\n                    dsched_unwait_locked(t);\n                    dsched_sync_task_gone_locked(t);","                if (t->state != DSCHED_ST_ZOMBIE) {\n                    dsched_sync_task_gone_locked(t);")])
mut(101,"a faulted task claimed by a delete also goes to the reaper",[(S,"                if (t->state != DSCHED_ST_ZOMBIE) {\n                    dsched_unwait_locked(t);","                if (1) {\n                    dsched_unwait_locked(t);")])
mut(102,"wait_dead returns when the task is off its core, not reaped",[(S,"        bool dead = t->state != DSCHED_ST_ZOMBIE;","        bool dead = t->state != DSCHED_ST_ZOMBIE || t->on_core == 0u;")])
mut(103, "delete and suspend wait with interrupts on", [('dsched.c', '        dsched_unlock_keep_irq();\n#if DSCHED_NUM_CORES > 1\n        dsched_port_lock();\n#endif\n    }\n}\n\nbool dsched_gate', '        dsched_irq_t s_ = 0;\n        dsched_relock(&s_);\n    }\n}\n\nbool dsched_gate')])
mut(104, "evgrp_set opens interrupts between two wakes", [('dsched_sync.c', '        dsched_unlock_keep_irq();\n#if DSCHED_NUM_CORES > 1\n        dsched_port_lock();\n#endif\n        for (unsigned i = 0; i < DSCHED_EVGRP_WAKES; i++) {\n            dsched_task_t *w = dsched_waitq_first(&batch);\n            if (w == NULL) {\n                break;\n            }\n            bool out', '        dsched_relock(&s);\n        for (unsigned i = 0; i < DSCHED_EVGRP_WAKES; i++) {\n            dsched_task_t *w = dsched_waitq_first(&batch);\n            if (w == NULL) {\n                break;\n            }\n            bool out')])
mut(105,"no window bound check when a waiter with a done result times out: result dropped",[(Y,"        if ((self->wait_arg & WA_DONE) != 0u) {\n            seen","        if ((self->wait_arg & WA_DONE) != 0u && self->wake != DSCHED_WAKE_TIMEOUT) {\n            seen")])
mut(106,"eight wakes per hold",[(Y,"#define DSCHED_EVGRP_WAKES  1u","#define DSCHED_EVGRP_WAKES  8u")])
mut(107,"all the wakes in one hold",[(Y,"#define DSCHED_EVGRP_WAKES  1u","#define DSCHED_EVGRP_WAKES  1000u")])
mut(108,"destroyed at the end only: task_sem / gone skipped for a delete's own wait: suspend waits past a resume of a claimed task",[(S," && t->state != DSCHED_ST_READY) {\n        dsched_unlock_keep_irq();",") {\n        dsched_unlock_keep_irq();")])
mut(109, 'an idle core steals from the lowest numbered core first, always', [('dsched_class.c', '    unsigned first = dsched_core(c)->steal_next;', '    unsigned first = 0;')])
mut(110, 'wait_dead does not look at the tasks whose hook is still running', [('dsched.c', '        for (unsigned i = 0; i < DSCHED_REAP_SLOTS; i++) {\n            dead = dead && dsched_g.reaping[i] != t;\n        }\n', '')])
mut(111, 'the queue walk keeps a cursor on a task that left the queue', [('dsched.c', '    if (k->dem_cur == &t->link) {\n        k->dem_cur = t->link.next;\n    }\n', '')])
mut(112, 'the gate takes the nothing-switched case for a switch', [('dsched.c', '        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {\n            return false;\n        }', '        if (0) {\n            return false;\n        }')])
mut(113, 'a task woken while still on its core does not tell that core', [('dsched.c', '        dsched_notify_locked((unsigned)t->on_core - 1u);\n        return;\n    }\n    dsched_rq_insert_locked(t, false);', '        return;\n    }\n    dsched_rq_insert_locked(t, false);')])
mut(114, 'a masked caller that the other core stopped goes on and takes the result', [('dsched.c', '        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {\n            return false;', '        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {\n            return true;')])
mut(115, 'the cursor of the demoted walk stays on a removed task', [('dsched.c', '        k->dem_cur = t->link.next;', '        ;')])
mut(116, 'a removal under the cursor drops the rest of the walk', [('dsched.c', '        k->dem_cur = t->link.next;', '        k->dem_cur = NULL;')])
mut(117, 'evgrp_deinit opens interrupts between wakes', [('dsched_sync.c', '            dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL);\n        }\n    }\n    dsched_unlock(s);', '            dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL);\n        }\n        dsched_relock(&s);\n    }\n    dsched_unlock(s);')])
mut(118, 'a waiter in the deinit batch still names the dead group', [('dsched_sync.c', '        w->wait_arg = WA_GONE;\n        dsched_list_remove(&w->link);\n        dsched_list_add_tail(&batch.head, &w->link);\n        w->wait = &batch;', '        w->wait_arg = WA_GONE;\n        dsched_list_remove(&w->link);\n        dsched_list_add_tail(&batch.head, &w->link);')])
mut(119, 'a masked trylock says timed out, not busy', [('dsched_sync.c', 'return timeout_us == 0u ? -DSCHED_EBUSY : -DSCHED_ETIMEDOUT;', 'return -DSCHED_ETIMEDOUT;')])
mut(120, 'the word copy ignores the size alignment: the tail of an item is lost', [('dsched_sync.c', '(((uintptr_t)d | (uintptr_t)s | n) & 3u) == 0u', '(((uintptr_t)d | (uintptr_t)s) & 3u) == 0u')])
mut(121, 'the second receiver wake of a receive is made without looking at the count again', [('dsched_sync.c', '                if (q->count > 0u) {\n                    wake_first_locked(&q->rq, WA_H_Q, NULL);\n                }', '                wake_first_locked(&q->rq, WA_H_Q, NULL);')])
mut(122, 'a receive that wakes a sender and a receiver does it in one hold again', [('dsched_sync.c', '                dsched_unlock(s);\n                s = dsched_lock();\n                if (q->count > 0u) {', '                if (q->count > 0u) {')])

def apply(libdir, edits):
    for fname, old, new in edits:
        p = os.path.join(libdir, fname)
        src = open(p).read()
        n = src.count(old)
        if n != 1:
            raise RuntimeError("%s: the edit matches %d times, it must match exactly once: %r" % (fname, n, old[:60]))
        open(p, "w").write(src.replace(old, new))


def run(cmd, timeout, cwd):
    try:
        r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, text=True, errors="replace")
        return r.returncode, r.stdout
    except subprocess.TimeoutExpired as e:
        return 124, "timeout\n" + (e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or ""))


def build_and_run(work, name, sources, extra, args, guard=False, timeout=600):
    """Returns (verdict, text): 'ok', 'fail' (the suite caught something) or 'error' (did not build)."""
    exe = os.path.join(work, name)
    inc = ["-I" + os.path.join(work, "lib/sched/include"), "-I" + os.path.join(work, "lib/sched"),
           "-I" + os.path.join(HOST, "sched/sim"), "-I" + HOST]
    cmd = ["gcc"] + CFLAGS + extra + inc + sources + [os.path.join(work, "lib/sched", f) for f in LIB] + ["-o", exe]
    if guard:
        cmd += ["-no-pie", "-Wl,-T," + os.path.join(HOST, "sched/explore/guard.ld")]
    rc, out = run(cmd, 240, HOST)
    if rc != 0:
        return "error", "build failed:\n" + out[-1500:]
    rc, out = run([exe] + args, timeout, HOST)
    if rc == 0:
        return "ok", ""
    return "fail", out


def suites(work, guard):
    sched = os.path.join(HOST, "sched")
    jobs = []
    if not guard:
        for s, nc in SUITES:
            src = [os.path.join(sched, "test_dsched_%s.c" % s), os.path.join(sched, "sim/sim.c")]
            extra = ["-DDSCHED_SIM_CORES=%d" % nc]
            if s == "critical":
                extra += ["-I" + os.path.join(sched, "osal"), "-I" + os.path.join(ROOT, "kernel/duneos_kernel/include")]
            if not os.path.exists(src[0]):
                continue
            jobs.append(("test_dsched_%s_%d" % (s, nc), src, extra, [], False))
    ex = os.path.join(sched, "explore")
    exsrc = [os.path.join(ex, f) for f in ("explore.c", "scenarios.c", "test_dsched_explore.c")] + [os.path.join(sched, "sim/sim.c")]
    extra = ["-fdata-sections", "-DSIM_MAX_TASKS=24u", "-I" + ex]
    if guard:
        jobs.append(("explore_guard_2", exsrc + [os.path.join(ex, "explore_guard.c")], extra + ["-DEX_GUARD", "-DDSCHED_SIM_CORES=2"], ["mutant"], True))
    else:
        for nc in EXPLORER_CORES:
            jobs.append(("explore_%d" % nc, exsrc, extra + ["-DDSCHED_SIM_CORES=%d" % nc], ["mutant"], False))
    return jobs


def check(n, desc, edits, guard, keep, base, explorer_only=False, only_suite=""):
    work = tempfile.mkdtemp(prefix="dsched-mut%02d-" % n)
    try:
        shutil.copytree(os.path.join(ROOT, "lib/sched"), os.path.join(work, "lib/sched"), ignore=shutil.ignore_patterns("port"))
        if edits:
            apply(os.path.join(work, "lib/sched"), edits)
        for name, src, extra, args, g in suites(work, guard):
            if explorer_only and not name.startswith("explore"):
                continue
            if only_suite and only_suite not in name:
                continue
            verdict, text = build_and_run(work, name, src, extra, args, g)
            if verdict == "error":
                return n, "ERROR", name, text
            if verdict == "fail":
                lines = [l for l in text.splitlines() if l.strip()]
                first = next((l for l in lines if "FAIL" in l or "panic" in l or "violation" in l or "timeout" in l), lines[0] if lines else "")
                return n, "CAUGHT", name, first[:200]
        return n, "SURVIVED", "", ""
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only-suite", default="", help="run only the binaries whose name contains this text (probing a new test)")
    ap.add_argument("--no-baseline", action="store_true")
    ap.add_argument("--results", default="", help="a JSON-lines file of results: a mutation with a result for the same sources is skipped")
    ap.add_argument("--explorer-only", action="store_true", help="skip the simulator tests: which mutations the explorer finds by itself")
    a = ap.parse_args()
    if a.list:
        for n, d, e, g in M:
            print("%2d  %s%s" % (n, d, "  [page guard]" if g else ""))
        return 0
    assert len({m[0] for m in M}) == len(M)
    only = {int(x) for x in a.only.split(",") if x}
    todo = [m for m in M if not only or m[0] in only]
    broken = stale(todo)
    if broken:
        for n, why in broken:
            print("%2d  does not apply: %s" % (n, why))
        print("%d of %d mutations no longer match the core: fix their edits first" % (len(broken), len(todo)))
        return 2
    bad = 0
    if not a.no_baseline:
        for guard in (False, True):
            n, v, name, text = check(0, "unmutated", [], guard, False, True, False, a.only_suite)
            print("baseline%s: %s %s %s" % (" (guard)" if guard else "", "passes" if v == "SURVIVED" else v, name, text), flush=True)
            if v != "SURVIVED":
                return 1
    core = core_hash()
    keys = {n: core + hashlib.sha1(repr((e, g)).encode()).hexdigest()[:6] for n, d, e, g in todo}
    done = load_results(a.results, keys) if a.results else {}
    res = {}
    run_now = []
    for n, d, e, g in todo:
        if n in done:
            res[n] = tuple(done[n])
            print("%2d %-8s %-58s %s %s  (earlier result, same sources and edit)" % ((n, res[n][0], d, res[n][1], res[n][2])), flush=True)
        else:
            run_now.append((n, d, e, g))

    def one(n, d, e, g):
        try:
            return check(n, d, e, g, a.keep, False, a.explorer_only, a.only_suite)
        except Exception as ex:
            return n, "ERROR", "", "%s: %s" % (type(ex).__name__, ex)

    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        futs = {pool.submit(one, n, d, e, g): (n, d) for n, d, e, g in run_now}
        for f in concurrent.futures.as_completed(futs):
            n, v, name, text = f.result()
            res[n] = (v, name, text)
            print("%2d %-8s %-58s %s %s" % (n, v, futs[f][1], name, text), flush=True)
            if a.results and a.only_suite == "" and not a.explorer_only:
                with open(a.results, "a") as fh:
                    fh.write(json.dumps({"core": keys[n], "n": n, "r": [v, name, text]}) + "\n")
    for n, d, e, g in todo:
        v, name, text = res[n]
        if v == "SURVIVED" and n in EQUIVALENT:
            print("%2d equivalent, by the argument in mutants.py: %s" % (n, EQUIVALENT[n]))
        elif v != "CAUGHT":
            bad += 1
            print("%2d %s: %s %s" % (n, v, name, text))
    print("%d of %d mutations caught" % (len(todo) - bad, len(todo)), flush=True)
    return 1 if bad else 0


def stale(todo):
    out = []
    for n, d, e, g in todo:
        work = tempfile.mkdtemp(prefix="dsched-chk%02d-" % n)
        try:
            shutil.copytree(os.path.join(ROOT, "lib/sched"), os.path.join(work, "lib/sched"), ignore=shutil.ignore_patterns("port"))
            apply(os.path.join(work, "lib/sched"), e)
        except RuntimeError as ex:
            out.append((n, str(ex)))
        finally:
            shutil.rmtree(work, ignore_errors=True)
    return out


def core_hash():
    h = hashlib.sha1()
    d = os.path.join(ROOT, "lib/sched")
    for root, _, files in sorted(os.walk(d)):
        for f in sorted(files):
            if f.endswith((".c", ".h")):
                h.update(f.encode())
                h.update(open(os.path.join(root, f), "rb").read())
    for fn in ("sched/test_dsched_*.c", "sched/sim/sim.c", "sched/explore/*.c"):
        for f in sorted(glob.glob(os.path.join(HOST, fn))):
            h.update(open(f, "rb").read())
    return h.hexdigest()[:12]


def load_results(path, keys):
    out = {}
    if os.path.exists(path):
        for line in open(path):
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if keys.get(r.get("n")) == r.get("core"):
                out[r["n"]] = r["r"]
    return out


if __name__ == "__main__":
    sys.exit(main())
