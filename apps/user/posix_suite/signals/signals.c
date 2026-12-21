#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "../harness/psx.h"

#define BOGUS_PID   999999999
#define SENDS       30
#define SEND_GAP_MS 60

static volatile sig_atomic_t s_caught;

static void on_signal(int sig)
{
    s_caught = sig;
}

static int install(int sig)
{
    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = on_signal;
    sigemptyset(&act.sa_mask);
    s_caught = 0;
    return sigaction(sig, &act, NULL);
}

PSX_CASE(sig_sets, "sigemptyset,sigfillset,sigaddset,sigdelset,sigismember")
{
    sigset_t set;
    PSX_CHECK(sigemptyset(&set) == 0);
    PSX_CHECK(sigismember(&set, SIGUSR1) == 0);
    PSX_CHECK(sigaddset(&set, SIGUSR1) == 0);
    PSX_CHECK(sigismember(&set, SIGUSR1) == 1);
    PSX_CHECK(sigismember(&set, SIGUSR2) == 0);
    PSX_CHECK(sigdelset(&set, SIGUSR1) == 0);
    PSX_CHECK(sigismember(&set, SIGUSR1) == 0);
    PSX_CHECK(sigfillset(&set) == 0);
    PSX_CHECK(sigismember(&set, SIGTERM) == 1 && sigismember(&set, SIGINT) == 1);
    /* <signal.h> expands the five set calls as macros with no range check; the
     * parenthesised name is the function a program that takes its address gets. */
    int (*add)(sigset_t *, int) = (sigaddset);
    int (*is)(const sigset_t *, int) = (sigismember);
    errno = 0;
    PSX_CHECK(add(&set, 9999) == -1 && errno == EINVAL);
    errno = 0;
    PSX_CHECK(is(&set, 9999) == -1 && errno == EINVAL);
    return PSX_PASS;
}

PSX_CASE(sig_handler, "signal,sigaction,raise")
{
    void (*prev)(int) = signal(SIGUSR1, on_signal);
    PSX_CHECK(prev == SIG_DFL);
    s_caught = 0;
    PSX_CHECK(raise(SIGUSR1) == 0);
    PSX_CHECK(s_caught == SIGUSR1);

    struct sigaction old;
    PSX_CHECK(install(SIGUSR1) == 0);
    PSX_CHECK(sigaction(SIGUSR1, NULL, &old) == 0);
    PSX_CHECK(old.sa_handler == on_signal);
    struct sigaction ign;
    memset(&ign, 0, sizeof(ign));
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    PSX_CHECK(sigaction(SIGUSR1, &ign, &old) == 0);
    PSX_CHECK(old.sa_handler == on_signal);
    s_caught = 0;
    PSX_CHECK(raise(SIGUSR1) == 0);
    PSX_CHECK(s_caught == 0);
    errno = 0;
    PSX_CHECK(signal(SIGKILL, on_signal) == SIG_ERR && errno == EINVAL);
    signal(SIGUSR1, SIG_DFL);
    return PSX_PASS;
}

PSX_CASE(sig_kill_probe, "kill,getpid")
{
    pid_t me = getpid();
    PSX_CHECK(me > 0);
    errno = 0;
#ifndef PSX_HOST
    /* DuneOS kill() reaches the caller's children only (spawn_kill_child). */
    PSX_CHECK(kill(me, 0) == -1 && errno == ESRCH);
#else
    PSX_CHECK(kill(me, 0) == 0);
#endif
    errno = 0;
    PSX_CHECK(kill(BOGUS_PID, 0) == -1 && errno == ESRCH);
    errno = 0;
    PSX_CHECK(kill(me, 9999) == -1 && errno == EINVAL);
    return PSX_PASS;
}

PSX_CASE(sig_kill_self, "kill,getpid,sigaction")
{
    PSX_REQUIRE(install(SIGTERM) == 0);
    errno = 0;
    int rc = kill(getpid(), SIGTERM);
    int err = errno;
    signal(SIGTERM, SIG_DFL);
#ifndef PSX_HOST
    /* A signal to the caller itself is raise(); kill() reaches children only, and
     * only 0, SIGINT, SIGTERM and SIGKILL (any other number is EINVAL). */
    PSX_CHECK(rc == -1 && err == ESRCH);
    PSX_CHECK(s_caught == 0);
#else
    (void)err;
    PSX_CHECK(rc == 0);
    PSX_CHECK(s_caught == SIGTERM);
#endif
    return PSX_PASS;
}

PSX_CASE(sig_mask, "sigprocmask,sigpending,raise,sigaddset,sigemptyset,sigismember")
{
    sigset_t block, old, pending;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    PSX_REQUIRE(install(SIGUSR1) == 0);
    int rc = sigprocmask(SIG_BLOCK, &block, &old);
    PSX_NOSYS(rc);
    PSX_CHECK(rc == 0);
    PSX_CHECK(sigismember(&old, SIGUSR1) == 0);
    PSX_CHECK(raise(SIGUSR1) == 0);
    PSX_CHECK(s_caught == 0);
    rc = sigpending(&pending);
    PSX_NOSYS(rc);
    PSX_CHECK(rc == 0 && sigismember(&pending, SIGUSR1) == 1);
    PSX_CHECK(sigprocmask(SIG_UNBLOCK, &block, NULL) == 0);
    PSX_CHECK(s_caught == SIGUSR1);
    PSX_CHECK(sigprocmask(SIG_SETMASK, &old, NULL) == 0);
    signal(SIGUSR1, SIG_DFL);
    return PSX_PASS;
}

PSX_CASE(sig_wait, "sigwait,sigwaitinfo,sigtimedwait,sigqueue,sigprocmask,sigaddset,sigemptyset")
{
    sigset_t set, old;
    siginfo_t info;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    int rc = sigprocmask(SIG_BLOCK, &set, &old);
    PSX_NOSYS(rc);
    PSX_REQUIRE(rc == 0);

    union sigval val;
    val.sival_int = 7;
    rc = sigqueue(getpid(), SIGUSR1, val);
    if (psx_nosys(rc)) {
        sigprocmask(SIG_SETMASK, &old, NULL);
        return psx_unsupported_at("ENOSYS");
    }
    PSX_CHECK(rc == 0);
    memset(&info, 0, sizeof(info));
    PSX_CHECK(sigwaitinfo(&set, &info) == SIGUSR1);
    PSX_CHECK(info.si_signo == SIGUSR1 && info.si_value.sival_int == 7);

    struct timespec shortwait = { 0, 50 * 1000000L };
    errno = 0;
    PSX_CHECK(sigtimedwait(&set, &info, &shortwait) == -1 && errno == EAGAIN);

    PSX_CHECK(raise(SIGUSR1) == 0);
    int got = 0;
    PSX_CHECK(sigwait(&set, &got) == 0 && got == SIGUSR1);
    PSX_CHECK(sigprocmask(SIG_SETMASK, &old, NULL) == 0);
    return PSX_PASS;
}

static void *sender(void *arg)
{
    (void)arg;
    psx_thread_block_signals();
    for (int i = 0; i < SENDS; i++) {
        psx_sleep_ms(SEND_GAP_MS);
        if (kill(getpid(), SIGUSR1) != 0) break;
    }
    return NULL;
}

static int delivery_works(void)
{
    install(SIGUSR1);
    int ok = kill(getpid(), SIGUSR1) == 0 && s_caught == SIGUSR1;
    s_caught = 0;
    return ok;
}

PSX_CASE(sig_pause, "pause,kill,getpid,signal,pthread_create,pthread_join")
{
    pthread_t t;
    if (!delivery_works()) return psx_unsupported_at("a signal to self is refused");
    PSX_REQUIRE(pthread_create(&t, NULL, sender, NULL) == 0);
    errno = 0;
    int rc = pause();
    int err = errno;
    PSX_CHECK(rc == -1 && err == EINTR);
    PSX_CHECK(s_caught == SIGUSR1);
    pthread_join(t, NULL);
    signal(SIGUSR1, SIG_DFL);
    return PSX_PASS;
}

PSX_CASE(sig_suspend, "sigsuspend,sigprocmask,kill,getpid,pthread_create,pthread_join")
{
    pthread_t t;
    sigset_t block, old, empty;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    sigemptyset(&empty);
    if (!delivery_works()) return psx_unsupported_at("a signal to self is refused");
    int rc = sigprocmask(SIG_BLOCK, &block, &old);
    PSX_NOSYS(rc);
    PSX_REQUIRE(rc == 0);
    PSX_REQUIRE(pthread_create(&t, NULL, sender, NULL) == 0);
    errno = 0;
    rc = sigsuspend(&empty);
    int err = errno;
    PSX_CHECK(rc == -1 && err == EINTR);
    PSX_CHECK(s_caught == SIGUSR1);
    pthread_join(t, NULL);
    sigprocmask(SIG_SETMASK, &old, NULL);
    signal(SIGUSR1, SIG_DFL);
    return PSX_PASS;
}

PSX_CASE(env_basic, "getenv,setenv,unsetenv")
{
    unsetenv("POSIXTS_A");
    PSX_CHECK(getenv("POSIXTS_A") == NULL);
    PSX_CHECK(setenv("POSIXTS_A", "one", 1) == 0);
    PSX_CHECK(strcmp(getenv("POSIXTS_A"), "one") == 0);
    PSX_CHECK(setenv("POSIXTS_A", "two", 0) == 0);
    PSX_CHECK(strcmp(getenv("POSIXTS_A"), "one") == 0);
    PSX_CHECK(setenv("POSIXTS_A", "two", 1) == 0);
    PSX_CHECK(strcmp(getenv("POSIXTS_A"), "two") == 0);
    PSX_CHECK(setenv("POSIXTS_B", "", 1) == 0);
    PSX_CHECK(getenv("POSIXTS_B") != NULL && getenv("POSIXTS_B")[0] == '\0');
    errno = 0;
    PSX_CHECK(setenv("", "x", 1) == -1 && errno == EINVAL);
    errno = 0;
    PSX_CHECK(setenv("A=B", "x", 1) == -1 && errno == EINVAL);
    PSX_CHECK(unsetenv("POSIXTS_A") == 0);
    PSX_CHECK(getenv("POSIXTS_A") == NULL);
    PSX_CHECK(unsetenv("POSIXTS_A") == 0);
    PSX_CHECK(unsetenv("POSIXTS_B") == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_sig_sets,       &psx_d_sig_handler, &psx_d_sig_kill_probe,
    &psx_d_sig_kill_self,  &psx_d_sig_mask,    &psx_d_sig_wait,
    &psx_d_sig_pause,      &psx_d_sig_suspend, &psx_d_env_basic,
};

PSX_MAIN("posixts_signals", s_cases)
