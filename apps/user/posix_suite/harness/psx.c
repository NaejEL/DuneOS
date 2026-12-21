#include "psx.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef PSX_HOST
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <pthread.h>
#define EOL "\n"
#else
#define EOL "\r\n"
#endif

#define LINE_CHARS   264
#define DETAIL_CHARS 60

static char s_detail[DETAIL_CHARS + 1];

static void set_detail(const char *text)
{
    size_t n = strlen(text);
    if (n > DETAIL_CHARS) n = DETAIL_CHARS;
    memcpy(s_detail, text, n);
    s_detail[n] = '\0';
    for (size_t i = 0; i < n; i++)
        if (s_detail[i] < ' ') s_detail[i] = ' ';
}

static int at(int result, int line, const char *expr)
{
    char text[LINE_CHARS];
    snprintf(text, sizeof(text), "l%d %s", line, expr);
    set_detail(text);
    return result;
}

int psx_fail_at(int line, const char *expr)       { return at(PSX_FAIL, line, expr); }
int psx_unresolved_at(int line, const char *expr) { return at(PSX_UNRESOLVED, line, expr); }

int psx_unsupported_at(const char *why)
{
    set_detail(why);
    return PSX_UNSUPPORTED;
}

int psx_nosys(long rc)
{
    return rc == ENOSYS || (rc == -1 && errno == ENOSYS);
}

#ifdef PSX_HOST
static const char *root(void)
{
    const char *r = getenv("PSX_ROOT");
    return r ? r : "/tmp/posix_suite_host";
}

static const char *scratch(const char *leaf, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", root(), leaf);
    mkdir(root(), 0777);
    mkdir(out, 0777);
    return out;
}

const char *psx_tmp(void)
{
    static char path[160];
    return scratch("tmp", path, sizeof(path));
}

const char *psx_sd(void)
{
    static char path[160];
    return scratch("sd", path, sizeof(path));
}

locale_t psx_locale(void)
{
    static locale_t loc;
    if (!loc) loc = newlocale(LC_ALL_MASK, "C", (locale_t)0);
    return loc;
}

int psx_clock_settable(void)
{
    return geteuid() == 0;
}

void psx_thread_block_signals(void)
{
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
}
#else
int psx_clock_settable(void) { return 1; }
const char *psx_tmp(void) { return "/tmp"; }
const char *psx_sd(void)  { return "/sd/posixts"; }

locale_t psx_locale(void) { return LC_GLOBAL_LOCALE; }
void psx_thread_block_signals(void) {}
#endif

void psx_path(char *out, size_t n, const char *base, const char *name)
{
    snprintf(out, n, "%s/%s", base, name);
}

void psx_sleep_ms(long ms)
{
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

long psx_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

int psx_wait_flag(volatile int *flag, int want, long limit_ms)
{
    for (long waited = 0; waited < limit_ms; waited += 5) {
        if (__atomic_load_n(flag, __ATOMIC_ACQUIRE) >= want) return 1;
        psx_sleep_ms(5);
    }
    return __atomic_load_n(flag, __ATOMIC_ACQUIRE) >= want;
}

static const char *const NAMES[] = { "PASS", "FAIL", "UNRESOLVED", "UNSUPPORTED" };

static void say(const char *text)
{
    write(STDOUT_FILENO, text, strlen(text));
}

int psx_run(const char *app, const psx_case_t *const *cases, int n, int argc, char **argv)
{
    const char *only = argc >= 2 ? argv[1] : NULL;
    char line[LINE_CHARS + DETAIL_CHARS];
    int ran = 0, not_pass = 0, hard = 0;

    for (int i = 0; i < n; i++) {
        const psx_case_t *c = cases[i];
        if (only && strcmp(only, c->id) != 0) continue;
        s_detail[0] = '\0';
        int skip = 0;
#ifdef PSX_HOST
        skip = c->board_only != NULL;
#endif
        int r = skip ? PSX_UNSUPPORTED : c->fn();
        if (skip) set_detail("board-only");
        ran++;
        if (r != PSX_PASS) not_pass++;
        if (r != PSX_PASS && !skip) hard++;
        snprintf(line, sizeof(line), "POSIXTS %s %s %s %s%s%s" EOL, app, c->id,
                 NAMES[r], c->ifaces, s_detail[0] ? " " : "", s_detail);
        say(line);
    }
    if (only && ran == 0) {
        not_pass = 1;
        hard = 1;
    }
    snprintf(line, sizeof(line), "POSIXTS-END %s %d %d" EOL, app, ran, not_pass);
    say(line);
#ifdef PSX_HOST
    return hard ? 1 : 0;
#else
    (void)hard;
    return not_pass ? 1 : 0;
#endif
}
