/*
 * libdune — signals (POSIX-04, ADR 064).
 *
 * A signal is a stop request the kernel delivers at a safe point, on the app's
 * own task. The handler table lives here, in the app: signal() and sigaction()
 * share it, and the kernel is told only which signals are caught or ignored
 * and the one function that runs a handler. raise() is synchronous and goes to
 * the kernel only when the default action ends the app.
 */

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "duneos/posix_signal.h"

/* Kernel exports (symbols.c). */
extern int  duneos_signal_register(void (*dispatch)(int), uint32_t caught, uint32_t ignored);
extern void duneos_exit(int code) __attribute__((noreturn));

static duneos_sigtab_t s_tab;

static void dispatch(int sig);

/* 0, or the -errno the kernel answered. */
static int publish(void)
{
    uint32_t caught, ignored;
    duneos_sigtab_masks(&s_tab, &caught, &ignored);
    return duneos_signal_register(caught ? dispatch : NULL, caught, ignored);
}

/* Runs on the app's own task, at a safe point, called by the kernel. */
static void dispatch(int sig)
{
    duneos_sighandler_t h = duneos_sigtab_take(&s_tab, sig);
    if (s_tab.handler[sig] != h) (void)publish();   /* SA_RESETHAND */
    if (h != DUNEOS_SIG_DFL && h != DUNEOS_SIG_IGN) h(sig);
}

/* Installs `handler` for `sig`, keeping the previous entry in *old_h and
 * *old_flags. The table changes only when the kernel accepted the masks. */
static int install(int sig, duneos_sighandler_t handler, int flags,
                   duneos_sighandler_t *old_h, int *old_flags)
{
    if (!duneos_sig_valid(sig)) return -EINVAL;
    int prev_flags;
    duneos_sighandler_t prev = duneos_sigtab_get(&s_tab, sig, &prev_flags);
    int rc = duneos_sigtab_set(&s_tab, sig, handler, flags);
    if (rc != 0) return rc;
    rc = publish();
    if (rc != 0) {
        (void)duneos_sigtab_set(&s_tab, sig, prev, prev_flags);
        return rc;
    }
    if (old_h) *old_h = prev;
    if (old_flags) *old_flags = prev_flags;
    return 0;
}

duneos_sighandler_t signal(int sig, duneos_sighandler_t handler)
{
    duneos_sighandler_t prev;
    int rc = install(sig, handler, 0, &prev, NULL);
    if (rc != 0) {
        errno = -rc;
        return SIG_ERR;
    }
    return prev;
}

int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    if (!duneos_sig_valid(sig)) {
        errno = EINVAL;
        return -1;
    }
    int flags;
    duneos_sighandler_t prev = duneos_sigtab_get(&s_tab, sig, &flags);
    if (act) {
        int rc = install(sig, act->sa_handler, act->sa_flags, NULL, NULL);
        if (rc != 0) {
            errno = -rc;
            return -1;
        }
    }
    if (old) {
        old->sa_handler = prev;
        memset(&old->sa_mask, 0, sizeof(old->sa_mask));
        old->sa_flags   = flags;
    }
    return 0;
}

int raise(int sig)
{
    if (!duneos_sig_valid(sig)) {
        errno = EINVAL;
        return -1;
    }
    duneos_sighandler_t h = duneos_sigtab_take(&s_tab, sig);
    if (h == DUNEOS_SIG_IGN) return 0;
    if (h != DUNEOS_SIG_DFL) {
        if (s_tab.handler[sig] != h) (void)publish();   /* SA_RESETHAND */
        h(sig);
        return 0;
    }
    if (duneos_sig_default_ignored(sig)) return 0;
    duneos_exit(duneos_sig_exit_code(sig));
}

void abort(void)
{
    raise(SIGABRT);
    s_tab.handler[SIGABRT] = DUNEOS_SIG_DFL;
    duneos_exit(duneos_sig_exit_code(SIGABRT));
}
