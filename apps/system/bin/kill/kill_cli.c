#include "kill_cli.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char KILL_CLI_USAGE[]    = "usage: kill [-s SIG | -SIG | -n NUM] PID... | kill -l [NUM]";
const char KILLALL_CLI_USAGE[] = "usage: killall [-SIG] NAME...";

static const struct { const char *name; int num; } s_sigs[] = {
    { "EXIT", 0 }, { "INT", KILL_SIGINT }, { "KILL", KILL_SIGKILL }, { "TERM", KILL_SIGTERM },
};

const char *kill_signal_name(int sig)
{
    for (unsigned i = 0; i < sizeof s_sigs / sizeof s_sigs[0]; i++)
        if (s_sigs[i].num == sig) return s_sigs[i].name;
    return NULL;
}

static void diag(kill_say_fn say, void *ctx, const char *fmt, const char *a)
{
    char line[160];
    snprintf(line, sizeof line, fmt, a);
    say(line, 1, ctx);
}

static int all_digits(const char *s)
{
    if (!*s) return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9') return 0;
    return 1;
}

/* A signal given by number or by name, with or without the SIG prefix. -1 when it is
 * not one DuneOS delivers. */
static int parse_signal(const char *s)
{
    if (all_digits(s)) {
        long v = strtol(s, NULL, 10);
        return kill_signal_name((int)v) && v < 100 ? (int)v : -1;
    }
    if (strncmp(s, "SIG", 3) == 0) s += 3;
    for (unsigned i = 0; i < sizeof s_sigs / sizeof s_sigs[0]; i++)
        if (strcmp(s_sigs[i].name, s) == 0 && s_sigs[i].num != 0) return s_sigs[i].num;
    return -1;
}

static int list_signals(int argc, char **argv, kill_say_fn say, void *ctx)
{
    if (argc > 3) {
        say(KILL_CLI_USAGE, 1, ctx);
        return KILL_EXIT_FAIL;
    }
    if (argc == 3) {
        const char *a = argv[2];
        int sig = all_digits(a) ? (int)strtol(a, NULL, 10) : parse_signal(a);
        if (all_digits(a) && sig > 128) sig -= 128;
        const char *name = sig > 0 ? kill_signal_name(sig) : NULL;
        if (!name) {
            diag(say, ctx, "kill: unsupported signal '%s'", a);
            return KILL_EXIT_FAIL;
        }
        if (all_digits(a)) {
            say(name, 0, ctx);
        } else {
            char num[16];
            snprintf(num, sizeof num, "%d", sig);
            say(num, 0, ctx);
        }
        return KILL_EXIT_OK;
    }
    say("INT KILL TERM", 0, ctx);
    return KILL_EXIT_OK;
}

static void report(const char *who, int pid, int rc, kill_say_fn say, void *ctx)
{
    char line[96];
    switch (rc) {
    case -ESRCH:  snprintf(line, sizeof line, "%s: (%d) - No such process", who, pid); break;
    case -EBUSY:  snprintf(line, sizeof line, "%s: (%d) - Operation not permitted", who, pid); break;
    case -EAGAIN: snprintf(line, sizeof line, "%s: (%d) - still starting, try again", who, pid); break;
    default:      snprintf(line, sizeof line, "%s: (%d) - failed (%d)", who, pid, rc); break;
    }
    say(line, 1, ctx);
}

int kill_cli_run(int argc, char **argv, kill_signal_fn sig, kill_say_fn say, void *ctx)
{
    if (argc == 0) {
        diag(say, ctx, "kill: no arguments received \xe2\x80\x94 command not run", "");
        return KILL_EXIT_FAIL;
    }

    int signo = KILL_SIGTERM;
    int i = 1;
    if (argc > 1 && strcmp(argv[1], "-l") == 0) return list_signals(argc, argv, say, ctx);
    if (argc > 1 && argv[1][0] == '-' && argv[1][1]) {
        const char *a = argv[1];
        if (strcmp(a, "-s") == 0 || strcmp(a, "-n") == 0) {
            if (argc < 3) {
                say(KILL_CLI_USAGE, 1, ctx);
                return KILL_EXIT_FAIL;
            }
            signo = parse_signal(argv[2]);
            if (signo < 0) {
                diag(say, ctx, "kill: unsupported signal '%s'", argv[2]);
                return KILL_EXIT_FAIL;
            }
            i = 3;
        } else if (strcmp(a, "--") == 0) {
            i = 2;
        } else {
            signo = parse_signal(a + 1);
            if (signo < 0) {
                diag(say, ctx, "kill: unsupported signal '%s'", a + 1);
                return KILL_EXIT_FAIL;
            }
            i = 2;
        }
    }
    if (i >= argc) {
        say(KILL_CLI_USAGE, 1, ctx);
        return KILL_EXIT_FAIL;
    }

    int status = KILL_EXIT_OK;
    for (; i < argc; i++) {
        if (!all_digits(argv[i])) {
            diag(say, ctx, "kill: bad pid '%s'", argv[i]);
            diag(say, ctx, "kill: to signal an app by name, use killall", "");
            status = KILL_EXIT_FAIL;
            continue;
        }
        int pid = (int)strtol(argv[i], NULL, 10);
        int rc = sig(pid, signo);
        if (rc != 0) {
            status = KILL_EXIT_FAIL;
            report("kill", pid, rc, say, ctx);
        }
    }
    return status;
}

typedef struct {
    char         **names;
    int            nnames;
    int            ceiling;
    int            signo;
    kill_signal_fn sig;
    kill_say_fn    say;
    void          *ctx;
    char           matched[KILLALL_MAX_NAMES];
    int            status;
} killall_walk_t;

/* The kernel numbers apps 2..INT_MAX and wraps from INT_MAX back to 2, so "born after
 * killall" is the forward distance on that ring, not a plain comparison. */
int killall_pid_is_newer(int pid, int ceiling)
{
    const long long ring = (long long)INT_MAX - 1;
    long long dist = ((long long)pid - ceiling) % ring;
    if (dist < 0) dist += ring;
    return dist > 0 && dist < ring / 2;
}

static int killall_visit(const kill_proc_t *p, void *arg)
{
    killall_walk_t *w = arg;
    if (w->ceiling > 0 && killall_pid_is_newer(p->pid, w->ceiling)) return 0;
    int hit = 0;
    for (int k = 0; k < w->nnames; k++) {
        if (strcmp(p->name, w->names[k]) != 0) continue;
        w->matched[k] = 1;
        hit = 1;
    }
    if (!hit) return 0;
    int rc = w->sig(p->pid, w->signo);
    if (rc != 0) {
        w->status = KILL_EXIT_FAIL;
        report("killall", p->pid, rc, w->say, w->ctx);
    }
    return 0;
}

int killall_cli_run(int argc, char **argv, kill_each_fn each, int pid_ceiling,
                    kill_signal_fn sig, kill_say_fn say, void *ctx)
{
    if (argc == 0) {
        diag(say, ctx, "killall: no arguments received \xe2\x80\x94 command not run", "");
        return KILL_EXIT_FAIL;
    }

    int signo = KILL_SIGTERM;
    int i = 1;
    if (argc > 1 && argv[1][0] == '-' && argv[1][1]) {
        if (strcmp(argv[1], "--") == 0) {
            i = 2;
        } else {
            signo = parse_signal(argv[1] + 1);
            if (signo < 0) {
                diag(say, ctx, "killall: unsupported signal '%s'", argv[1] + 1);
                return KILL_EXIT_FAIL;
            }
            i = 2;
        }
    }
    if (i >= argc) {
        say(KILLALL_CLI_USAGE, 1, ctx);
        return KILL_EXIT_FAIL;
    }
    if (argc - i > KILLALL_MAX_NAMES) {
        say("killall: too many names (at most 32), nothing signalled", 1, ctx);
        return KILL_EXIT_FAIL;
    }

    killall_walk_t w = { .names = argv + i, .nnames = argc - i, .ceiling = pid_ceiling,
                         .signo = signo, .sig = sig, .say = say, .ctx = ctx,
                         .status = KILL_EXIT_OK };
    if (each(killall_visit, &w) < 0) {
        say("killall: /proc: cannot list processes", 1, ctx);
        return KILL_EXIT_FAIL;
    }
    for (int k = 0; k < w.nnames; k++) {
        if (w.matched[k]) continue;
        char line[160];
        snprintf(line, sizeof line, "killall: %s: no process killed", w.names[k]);
        say(line, 1, ctx);
        w.status = KILL_EXIT_FAIL;
    }
    return w.status;
}
