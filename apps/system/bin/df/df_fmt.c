#include "df_fmt.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

int df_parse_mounts(const char *text, df_mount_t *out, int max)
{
    int n = 0;
    for (const char *p = text; *p && n < max;) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[96];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = eol ? eol + 1 : p + len;

        char type[DF_TYPE_MAX], dir[DF_DIR_MAX];
        if (sscanf(line, "%15s %31s", type, dir) != 2) continue;
        memcpy(out[n].type, type, sizeof type);
        memcpy(out[n].dir, dir, sizeof dir);
        n++;
    }
    return n;
}

const df_mount_t *df_mount_for(const df_mount_t *mounts, int n, const char *path)
{
    const df_mount_t *best = NULL;
    size_t best_len = 0;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(mounts[i].dir);
        int root = len == 1 && mounts[i].dir[0] == '/';
        if (strncmp(path, mounts[i].dir, len) != 0) continue;
        if (!root && path[len] != '\0' && path[len] != '/') continue;
        if (!best || len > best_len) {
            best = &mounts[i];
            best_len = len;
        }
    }
    return best;
}

static void human(uint64_t bytes, char out[24])
{
    static const char suffix[] = "BKMGT";
    unsigned i = 0;
    uint64_t div = 1;
    while (bytes / div >= 1024 && suffix[i + 1]) {
        div *= 1024;
        i++;
    }
    if (i == 0) {
        snprintf(out, 24, "%lu", (unsigned long)bytes);
        return;
    }
    uint64_t whole = bytes / div, tenth = (bytes * 10 / div) % 10;
    if (whole < 10) snprintf(out, 24, "%lu.%lu%c", (unsigned long)whole, (unsigned long)tenth, suffix[i]);
    else            snprintf(out, 24, "%lu%c", (unsigned long)whole, suffix[i]);
}

static void row(const df_env_t *e, int human_units, const char *type, const char *dir,
                uint64_t total, uint64_t freeb)
{
    uint64_t used = total > freeb ? total - freeb : 0;
    char st[24], su[24], sa[24], pct[8], line[128];
    if (human_units) {
        human(total, st);
        human(used, su);
        human(freeb, sa);
    } else {
        snprintf(st, sizeof st, "%lu", (unsigned long)(total / 1024));
        snprintf(su, sizeof su, "%lu", (unsigned long)(used / 1024));
        snprintf(sa, sizeof sa, "%lu", (unsigned long)(freeb / 1024));
    }
    if (total == 0) snprintf(pct, sizeof pct, "-");
    else            snprintf(pct, sizeof pct, "%lu%%", (unsigned long)((used * 100 + total - 1) / total));
    snprintf(line, sizeof line, "%-20s %9s %9s %9s %4s %s", type, st, su, sa, pct, dir);
    e->say(line, 0, e->ctx);
}

int df_run(const df_env_t *e, int argc, char **argv)
{
    int human_units = 0, all = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'h') human_units = 1;
            else if (*f == 'k') human_units = 0;
            else if (*f == 'a') all = 1;
            else {
                char line[64];
                snprintf(line, sizeof line, "df: invalid option -- '%c'", *f);
                e->say(line, 1, e->ctx);
                e->say(DF_USAGE, 1, e->ctx);
                return DF_EXIT_USAGE;
            }
        }
    }

    e->say(human_units ? "Filesystem             Size      Used Available Use% Mounted on"
                       : "Filesystem           1K-blocks      Used Available Use% Mounted on",
           0, e->ctx);

    if (i >= argc) {
        for (int m = 0; m < e->n_mounts; m++) {
            uint64_t total, freeb;
            if (e->info(e->ctx, e->mounts[m].dir, &total, &freeb) != 0) {
                if (!all) continue;
                total = freeb = 0;
            }
            row(e, human_units, e->mounts[m].type, e->mounts[m].dir, total, freeb);
        }
        return DF_EXIT_OK;
    }

    int status = DF_EXIT_OK;
    for (; i < argc; i++) {
        char path[256], line[320];
        if (argv[i][0] == '/') snprintf(path, sizeof path, "%s", argv[i]);
        else snprintf(path, sizeof path, "%s%s%s", e->cwd, strcmp(e->cwd, "/") ? "/" : "", argv[i]);

        const df_mount_t *m = df_mount_for(e->mounts, e->n_mounts, path);
        uint64_t total = 0, freeb = 0;
        int rc = e->info(e->ctx, path, &total, &freeb);
        if (!e->exists(e->ctx, path) || (rc != 0 && !m)) {
            snprintf(line, sizeof line, "df: %s: No such file or directory", argv[i]);
            e->say(line, 1, e->ctx);
            status = DF_EXIT_FAIL;
            continue;
        }
        row(e, human_units, m ? m->type : "unknown", m ? m->dir : path, rc == 0 ? total : 0,
            rc == 0 ? freeb : 0);
    }
    return status;
}
