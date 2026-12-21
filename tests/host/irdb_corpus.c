/*
 * IR-03 AC14 — an opt-in corpus run: every `.ir` file of a Flipper-IRDB
 * checkout goes through the shipped streaming reader, and the result is
 * printed as
 *
 *   files=<n> records=<m> structural_errors=<k>
 *   unsendable <protocol or "raw: ..."> <count>
 *
 * IRDB_DIR names the checkout (`make -C tests/host irdb-corpus IRDB_DIR=...`).
 * With it unset the run is skipped and succeeds: this is not a CI gate, and the
 * corpus is never part of the repository (CC0 data, fetched by the developer).
 * A structural error makes the exit status non-zero.
 */

#define _XOPEN_SOURCE 700
#include "duneos/ir_decode.h"
#include "duneos/ir_file.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static long g_files, g_records, g_errors;

#define MAXKEYS 64
static struct { char key[40]; long n; } g_unsendable[MAXKEYS];
static int g_nkeys;

static void count_unsendable(const char *key)
{
    for (int i = 0; i < g_nkeys; i++)
        if (strcmp(g_unsendable[i].key, key) == 0) { g_unsendable[i].n++; return; }
    if (g_nkeys < MAXKEYS) {
        snprintf(g_unsendable[g_nkeys].key, sizeof(g_unsendable[0].key), "%s", key);
        g_unsendable[g_nkeys++].n = 1;
    }
}

static int fd_read(void *ctx, void *buf, size_t cap)
{
    ssize_t n = read(*(int *)ctx, buf, cap);
    return n < 0 ? -errno : (int)n;
}

static bool has_ir_ext(const char *p)
{
    size_t n = strlen(p);
    return n > 3 && strcasecmp(p + n - 3, ".ir") == 0;
}

static int visit(const char *path, const struct stat *sb, int type, struct FTW *ftw)
{
    (void)sb; (void)ftw;
    if (type != FTW_F || !has_ir_ext(path)) return 0;
    g_files++;

    int fd = open(path, O_RDONLY);
    if (fd < 0) { g_errors++; fprintf(stderr, "open %s\n", path); return 0; }
    static char buf[2048];
    static uint32_t raw[IR_FILE_RAW_MAX];
    ir_reader_t rd;
    ir_reader_init(&rd, fd_read, &fd, buf, sizeof(buf), raw, IR_FILE_RAW_MAX);
    for (;;) {
        ir_file_record_t rec;
        int rc = ir_reader_next(&rd, &rec);
        if (rc < 0) { g_errors++; fprintf(stderr, "structural: %s (%d)\n", path, rc); break; }
        if (rc == 0) break;
        g_records++;
        if (rec.sendable) continue;
        char key[40];
        if (rec.type == IR_FILE_RAW)
            snprintf(key, sizeof(key), "raw: %s",
                     rec.raw_n != rec.raw_total ? "over 1024 durations"
                     : rec.raw_n == 0 ? "empty" : "carrier out of range");
        else
            snprintf(key, sizeof(key), "%.30s", rec.protocol);
        count_unsendable(key);
    }
    close(fd);
    return 0;
}

int main(void)
{
    const char *dir = getenv("IRDB_DIR");
    if (!dir || !*dir) {
        puts("irdb-corpus: IRDB_DIR not set, skipped");
        return 0;
    }
    if (nftw(dir, visit, 16, FTW_PHYS) != 0) {
        fprintf(stderr, "irdb-corpus: cannot walk %s\n", dir);
        return 2;
    }
    printf("files=%ld records=%ld structural_errors=%ld\n", g_files, g_records, g_errors);
    for (int i = 0; i < g_nkeys; i++)
        printf("unsendable %s %ld\n", g_unsendable[i].key, g_unsendable[i].n);
    return g_errors ? 1 : 0;
}
