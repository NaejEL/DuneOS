#pragma once

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * POSIX-04: the signal rules the kernel and libdune share, free of the
 * scheduler so a host test drives them. A signal is a stop request delivered at
 * a safe point (ADR 064): the handler table lives in the app, the kernel keeps
 * two bit masks and one dispatch pointer per slot.
 */

#define DUNEOS_NSIG 32

typedef void (*duneos_sighandler_t)(int);

/* Same encodings as SIG_DFL and SIG_IGN, spelled here so a host libc whose
 * values differ cannot change the table. */
#define DUNEOS_SIG_DFL ((duneos_sighandler_t)0)
#define DUNEOS_SIG_IGN ((duneos_sighandler_t)1)

/* The only sa_flags a handler may carry (0 or SA_RESETHAND). */
#define DUNEOS_SA_FLAGS_MASK SA_RESETHAND

static inline bool duneos_sig_valid(int sig)
{
    return sig > 0 && sig < DUNEOS_NSIG;
}

/* SIGKILL and SIGSTOP take no handler and cannot be ignored. */
static inline bool duneos_sig_catchable(int sig)
{
    return duneos_sig_valid(sig) && sig != SIGKILL && sig != SIGSTOP;
}

/* The signals whose default action is to do nothing. */
static inline bool duneos_sig_default_ignored(int sig)
{
    return sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH;
}

/* What the kernel does with the masks an app registers: 0 to store them, or
 * -errno. A captured run (the QEMU payload) takes no handler, because it runs on
 * the shell's task and a handler would outlive the run's checkpoint: it gets
 * -EPERM for a caught signal and, for a table of defaults and ignores, 0 with
 * nothing stored (*store false), so the shell's own slot is never touched. A
 * task of no app gets -EPERM. */
int duneos_signal_register_check(bool captured, bool has_slot, bool has_dispatch,
                                 uint32_t caught, uint32_t ignored, bool *store);

/* kill() may send these; 0 only probes the target. */
static inline bool duneos_signal_kill_allowed(int sig)
{
    return sig == 0 || sig == SIGINT || sig == SIGTERM || sig == SIGKILL;
}

/* The status of an app a signal's default action ended. */
static inline int duneos_sig_exit_code(int sig)
{
    return 128 + sig;
}

/* The app's handler table: one handler per signal and the signals whose
 * handler is reset to SIG_DFL after one delivery. signal() and sigaction()
 * share it. */
typedef struct {
    duneos_sighandler_t handler[DUNEOS_NSIG];
    uint32_t            resethand;
} duneos_sigtab_t;

static inline duneos_sighandler_t duneos_sigtab_get(const duneos_sigtab_t *t, int sig,
                                                    int *flags)
{
    if (flags) *flags = (t->resethand >> sig) & 1u ? SA_RESETHAND : 0;
    return t->handler[sig];
}

/* 0, or -EINVAL for a signal that is out of range or cannot be caught, or an
 * sa_flags other than 0 and SA_RESETHAND. */
static inline int duneos_sigtab_set(duneos_sigtab_t *t, int sig,
                                    duneos_sighandler_t handler, int flags)
{
    if (!duneos_sig_catchable(sig)) return -EINVAL;
    if (flags & ~DUNEOS_SA_FLAGS_MASK) return -EINVAL;
    t->handler[sig] = handler;
    if (flags & SA_RESETHAND) t->resethand |= 1u << sig;
    else t->resethand &= ~(1u << sig);
    return 0;
}

/* The signals the kernel is told about. */
static inline void duneos_sigtab_masks(const duneos_sigtab_t *t, uint32_t *caught,
                                       uint32_t *ignored)
{
    uint32_t c = 0, i = 0;
    for (int sig = 1; sig < DUNEOS_NSIG; sig++) {
        if (t->handler[sig] == DUNEOS_SIG_IGN) i |= 1u << sig;
        else if (t->handler[sig] != DUNEOS_SIG_DFL) c |= 1u << sig;
    }
    *caught  = c;
    *ignored = i;
}

/* The handler a delivery runs; SA_RESETHAND takes it off the table first. */
static inline duneos_sighandler_t duneos_sigtab_take(duneos_sigtab_t *t, int sig)
{
    duneos_sighandler_t h = t->handler[sig];
    if ((t->resethand >> sig) & 1u) {
        t->handler[sig] = DUNEOS_SIG_DFL;
        t->resethand &= ~(1u << sig);
    }
    return h;
}

/* What a safe point does with the stop request its slot holds. */
typedef enum {
    DUNEOS_SIGACT_NONE,      /* nothing pending, or already delivered */
    DUNEOS_SIGACT_EXIT,      /* the app leaves by itself */
    DUNEOS_SIGACT_HANDLE,    /* run the app's handler, then the call is EINTR */
    DUNEOS_SIGACT_DISCARD,   /* SIG_IGN: dropped, the call is still EINTR */
} duneos_sigact_t;

/* The request a slot holds: `sig` is SIGINT (Ctrl-C), SIGTERM (stop by name)
 * or SIGKILL (kill). The deadline is not this function's business: whatever
 * it answers, a request still pending after DUNEOS_STOP_GRACE_MS is forced
 * (duneos_supervisor_stop_decide), a handler or SIG_IGN cannot cancel it. */
duneos_sigact_t duneos_signal_at_safe_point(bool pending, bool delivered, int sig,
                                            uint32_t caught, uint32_t ignored,
                                            bool has_dispatch);
