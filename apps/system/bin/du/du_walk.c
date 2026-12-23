#include "du_walk.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const du_env_t *env;
    char            real[DU_PATH_MAX];
    char            disp[DU_PATH_MAX];
    char            scratch[DU_PATH_MAX];
    int             depth;
    int             summary, human;
    uint64_t        total_kib;
} walk_t;

static void human(uint64_t kib, char out[24])
{
    static const char suffix[] = "KMGT";
    unsigned i = 0;
    uint64_t div = 1;
    while (kib / div >= 1024 && suffix[i + 1]) {
        div *= 1024;
        i++;
    }
    uint64_t whole = kib / div, tenth = (kib * 10 / div) % 10;
    if (whole < 10) snprintf(out, 24, "%lu.%lu%c", (unsigned long)whole, (unsigned long)tenth, suffix[i]);
    else                           snprintf(out, 24, "%lu%c", (unsigned long)whole, suffix[i]);
}

static void line(const walk_t *w, uint64_t kib)
{
    char size[24], text[DU_PATH_MAX + 24];
    if (w->human) human(kib, size);
    else snprintf(size, sizeof size, "%lu", (unsigned long)kib);
    snprintf(text, sizeof text, "%s\t%s", size, w->disp);
    w->env->say(text, 0, w->env->ctx);
}

static void dir_total(walk_t *w, uint64_t *kib, int top);

static void visit(void *vctx, const char *name, int is_dir, uint64_t size)
{
    walk_t *w = vctx;
    size_t rl = strlen(w->real), dl = strlen(w->disp);
    if (rl + strlen(name) + 2 >= DU_PATH_MAX || dl + strlen(name) + 2 >= DU_PATH_MAX) return;

    snprintf(w->real + rl, DU_PATH_MAX - rl, "%s%s", rl && w->real[rl - 1] == '/' ? "" : "/", name);
    snprintf(w->disp + dl, DU_PATH_MAX - dl, "%s%s", dl && w->disp[dl - 1] == '/' ? "" : "/", name);

    if (!is_dir) {
        w->total_kib += (size + 1023) / 1024;
    } else if (w->depth < DU_MAX_DEPTH) {
        uint64_t sub;
        w->depth++;
        dir_total(w, &sub, 0);
        w->depth--;
        w->total_kib += sub;
    }
    w->real[rl] = '\0';
    w->disp[dl] = '\0';
}

/* The total of the directory named by w->real, with its own line printed after the
 * entries unless -s. */
static void dir_total(walk_t *w, uint64_t *kib, int top)
{
    uint64_t saved = w->total_kib;
    w->total_kib = 0;
    w->env->scan(w->env->ctx, w->real, w->scratch, visit, w);
    *kib = w->total_kib;
    w->total_kib = saved;
    if (!w->summary || top) line(w, *kib);
}

int du_run(const du_env_t *env, int argc, char **argv)
{
    walk_t w = { .env = env };
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        for (const char *f = a + 1; *f; f++) {
            if (*f == 's') w.summary = 1;
            else if (*f == 'h') w.human = 1;
            else if (*f == 'k') w.human = 0;
            else {
                char text[64];
                snprintf(text, sizeof text, "du: invalid option -- '%c'", *f);
                env->say(text, 1, env->ctx);
                env->say(DU_USAGE, 1, env->ctx);
                return DU_EXIT_USAGE;
            }
        }
    }

    const char *dot[] = { "." };
    const char **ops = i < argc ? (const char **)&argv[i] : dot;
    int nops = i < argc ? argc - i : 1;

    int status = DU_EXIT_OK;
    for (int k = 0; k < nops; k++) {
        const char *op = ops[k];
        if (op[0] == '/') snprintf(w.real, sizeof w.real, "%s", op);
        else if (strcmp(op, ".") == 0) snprintf(w.real, sizeof w.real, "%s", env->cwd);
        else snprintf(w.real, sizeof w.real, "%s%s%s", env->cwd, strcmp(env->cwd, "/") ? "/" : "", op);
        snprintf(w.disp, sizeof w.disp, "%s", op);

        int is_dir = 0;
        uint64_t size = 0;
        int rc = strcmp(w.real, "/") == 0 ? (is_dir = 1, 0) : env->stat(env->ctx, w.real, &is_dir, &size);
        if (rc != 0) {
            char text[DU_PATH_MAX + 64];
            snprintf(text, sizeof text, "du: %s: %s", op,
                     rc == -ENOENT ? "No such file or directory" : "cannot access");
            env->say(text, 1, env->ctx);
            status = DU_EXIT_FAIL;
            continue;
        }
        if (!is_dir) {
            w.total_kib = (size + 1023) / 1024;
            line(&w, w.total_kib);
            continue;
        }
        w.depth = 0;
        uint64_t kib;
        dir_total(&w, &kib, 1);
    }
    return status;
}
