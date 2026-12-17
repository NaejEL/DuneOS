/*
 * libdune — signal sets and the calls DuneOS refuses (POSIX-04).
 *
 * <signal.h> expands the five set operations as macros, so these exist for the
 * program that takes their address. No signal is ever blocked or queued: a
 * signal is delivered at a safe point, never asynchronously, so there is
 * nothing for a mask to hold back. Every call that would need one reports
 * ENOSYS, which lets portable code link and test for it (ADR 064).
 */

#include <errno.h>
#include <signal.h>

#undef sigaddset
#undef sigdelset
#undef sigemptyset
#undef sigfillset
#undef sigismember

#define SIG_BIT(sig) ((sigset_t)1 << (sig))
#define SIG_OK(sig)  ((sig) > 0 && (sig) < 32)

int sigemptyset(sigset_t *set)
{
    if (!set) { errno = EINVAL; return -1; }
    *set = 0;
    return 0;
}

int sigfillset(sigset_t *set)
{
    if (!set) { errno = EINVAL; return -1; }
    *set = ~(sigset_t)0;
    return 0;
}

int sigaddset(sigset_t *set, int sig)
{
    if (!set || !SIG_OK(sig)) { errno = EINVAL; return -1; }
    *set |= SIG_BIT(sig);
    return 0;
}

int sigdelset(sigset_t *set, int sig)
{
    if (!set || !SIG_OK(sig)) { errno = EINVAL; return -1; }
    *set &= ~SIG_BIT(sig);
    return 0;
}

int sigismember(const sigset_t *set, int sig)
{
    if (!set || !SIG_OK(sig)) { errno = EINVAL; return -1; }
    return (*set & SIG_BIT(sig)) != 0;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
    (void)how; (void)set; (void)old;
    errno = ENOSYS;
    return -1;
}

int sigpending(sigset_t *set)
{
    (void)set;
    errno = ENOSYS;
    return -1;
}

int sigsuspend(const sigset_t *mask)
{
    (void)mask;
    errno = ENOSYS;
    return -1;
}

/* Returns the error number, as POSIX defines sigwait(), and sets nothing. */
int sigwait(const sigset_t *set, int *sig)
{
    (void)set; (void)sig;
    return ENOSYS;
}

int sigqueue(__pid_t pid, int sig, const union sigval value)
{
    (void)pid; (void)sig; (void)value;
    errno = ENOSYS;
    return -1;
}

int sigtimedwait(const sigset_t *set, siginfo_t *info, const struct timespec *timeout)
{
    (void)set; (void)info; (void)timeout;
    errno = ENOSYS;
    return -1;
}

int sigwaitinfo(const sigset_t *set, siginfo_t *info)
{
    (void)set; (void)info;
    errno = ENOSYS;
    return -1;
}
