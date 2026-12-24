/*
 * kernel/duneos_loader/src/exec_pool.c: where the CardPuter's apps land through boot
 * and the access-point / Wi-Fi paths (BENCH-FIX-01), replayed from the shipped source on
 * the trace in fixtures/exec_replay.txt. The same trace is replayed by the Python model
 * of tools/dbt/rambudget.py (test_rambudget.py), so the two cannot drift.
 *
 * Each `seq` block starts a fresh pool. A `load`/`unload` line gives the offset the
 * loader's rule must give; `refused` ends a block whose last load finds no extent.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/exec_pool.h"
#include "tassert.h"

#ifndef EXEC_TRACE
#error "EXEC_TRACE must name fixtures/exec_replay.txt"
#endif

#define MAX_APPS 16

typedef struct {
    char   name[24];
    size_t off;
    size_t len;
    int    live;
} placed_t;

static placed_t s_placed[MAX_APPS];

static placed_t *find(const char *name)
{
    for (int i = 0; i < MAX_APPS; i++)
        if (s_placed[i].live && strcmp(s_placed[i].name, name) == 0) return &s_placed[i];
    return NULL;
}

static placed_t *slot(void)
{
    for (int i = 0; i < MAX_APPS; i++)
        if (!s_placed[i].live) return &s_placed[i];
    return NULL;
}

typedef int (*alloc_fn)(duneos_exec_pool_t *, size_t, size_t *);

/* Returns the number of loads refused; a block replays to its end either way. */
static int replay_block(FILE *f, long start, size_t pool, alloc_fn alloc, int check_offsets,
                        char *refused_name, size_t refused_cap)
{
    duneos_exec_pool_t p;
    char op[16], name[24];
    unsigned long size, off;
    char line[96];
    int refused = 0;

    memset(s_placed, 0, sizeof(s_placed));
    duneos_exec_pool_init(&p, pool);
    fseek(f, start, SEEK_SET);
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "seq ", 4) == 0) break;
        off = 0;
        if (sscanf(line, "%15s %23s %lu %lu", op, name, &size, &off) < 3) continue;
        if (strcmp(op, "load") == 0 || strcmp(op, "refused") == 0) {
            size_t at = 0;
            int rc = alloc(&p, size, &at);
            if (rc != 0) {
                if (!refused && refused_name) snprintf(refused_name, refused_cap, "%s", name);
                refused++;
                continue;
            }
            placed_t *s = slot();
            snprintf(s->name, sizeof(s->name), "%s", name);
            s->off = at;
            s->len = size;
            s->live = 1;
            if (check_offsets) {
                CHECK(strcmp(op, "refused") != 0);
                CHECK_INT(at, off);
            }
        } else if (strcmp(op, "unload") == 0) {
            placed_t *s = find(name);
            if (!s) continue;
            CHECK_INT(duneos_exec_pool_free(&p, s->off, s->len), 0);
            s->live = 0;
        }
    }
    return refused;
}

static int run(void)
{
    FILE *f = fopen(EXEC_TRACE, "r");
    CHECK(f != NULL);
    if (!f) return 1;

    char line[96];
    size_t pool = 0;
    long starts[8];
    char names[8][16];
    int refuses[8], nseq = 0;
    long pos = 0;

    while (fgets(line, sizeof(line), f)) {
        long next = ftell(f);
        if (strncmp(line, "pool ", 5) == 0) pool = (size_t)strtoul(line + 5, NULL, 10);
        if (strncmp(line, "seq ", 4) == 0 && nseq < 8) {
            char refuses_word[16] = "";
            sscanf(line + 4, "%15s %15s", names[nseq], refuses_word);
            refuses[nseq] = refuses_word[0] != '\0';
            starts[nseq++] = next;
        }
        pos = next;
    }
    (void)pos;
    CHECK_INT(pool, 65536);
    CHECK_INT(nseq, 5);

    for (int i = 0; i < nseq; i++) {
        char refused[24] = "";
        int n = replay_block(f, starts[i], pool, duneos_exec_pool_alloc_zoned, 1, refused,
                             sizeof(refused));
        CHECK_INT(n, refuses[i] ? 1 : 0);
    }

    /* The rule before this change, on the same sequences: the bench refusal reproduces, and
     * so do the return paths of (b), (c) and (d). */
    for (int i = 0; i < nseq; i++) {
        char refused[24] = "";
        int n = replay_block(f, starts[i], pool, duneos_exec_pool_alloc, 0, refused,
                             sizeof(refused));
        if (strcmp(names[i], "a") == 0) CHECK_INT(n, 0);
        else                            CHECK(n > 0);
        if (strcmp(names[i], "bench") == 0) CHECK_STR(refused, "settings");
    }
    fclose(f);
    return 0;
}

int main(void)
{
    run();
    return t_report("test_exec_replay");
}
