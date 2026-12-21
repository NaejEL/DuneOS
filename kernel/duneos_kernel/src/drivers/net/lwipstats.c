/*
 * lwIP's counters as a published file — see lwipstats.h. Calibration build only.
 *
 * The text and the file's bytes are static, guarded by the caller's lock (netmem.c
 * publishes under its own), so the unit costs nothing in a shipped image: it is not
 * compiled there.
 */

#include "lwipstats.h"

#include <stdio.h>
#include <string.h>

#ifndef LWIPSTATS_HOST
#ifndef LWIPSTATS_FILE
#define LWIPSTATS_FILE AMBIENT_LWIPSTATS_PATH
#endif
#ifndef LWIPSTATS_DIR
#define LWIPSTATS_DIR AMBIENT_STATE_DIR
#endif
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/ambient.h"
#endif

static int is_pbuf(const char *name)
{
    return strncmp(name, "PBUF", 4) == 0;
}

size_t lwipstats_format(char *out, size_t cap, const hal_lwip_stats_t *s)
{
    if (cap < 64u) return 0;

    size_t at = 0;
    if (s->npools == 0 && !s->has_mem) {
        /* ESP-IDF's lwIP allocates its pools from the heap (MEMP_MEM_MALLOC) and the heap
         * with libc malloc, which turns MEMP_STATS and MEM_STATS off even with LWIP_STATS:
         * the file used to read back as 1535 spaces. Say so rather than look empty. */
        int n = snprintf(out, cap, "lwipstats unavailable: this lwIP build keeps no pool or heap counters\n");
        at = (n > 0 && (size_t)n < cap - 1u) ? (size_t)n : 0;
        goto full;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < s->npools; i++) {
            const hal_lwip_stat_row_t *r = &s->pool[i];
            if ((pass == 0) == is_pbuf(r->name)) continue;
            int n = snprintf(out + at, cap - at, "%s %s used %u max %u err %u\n",
                             pass == 0 ? "memp" : "pbuf", r->name, (unsigned)r->used,
                             (unsigned)r->max, (unsigned)r->err);
            if (n < 0 || (size_t)n >= cap - at - 1u) goto full;
            at += (size_t)n;
        }
    }
    if (s->has_mem) {
        int n = snprintf(out + at, cap - at, "mem heap avail %u used %u max %u err %u\n",
                         (unsigned)s->mem.avail, (unsigned)s->mem.used,
                         (unsigned)s->mem.max, (unsigned)s->mem.err);
        if (n < 0 || (size_t)n >= cap - at - 1u) goto full;
        at += (size_t)n;
    }

full:
    out[at] = '\0';
    size_t content = at;
    memset(out + at, ' ', cap - 1u - at);
    out[cap - 1u] = '\n';
    return content;
}

#ifndef LWIPSTATS_HOST

static char s_text[LWIPSTATS_FILE_SIZE];
static hal_lwip_stats_t s_stats;

static int render(void)
{
    memset(&s_stats, 0, sizeof(s_stats));
    if (hal_lwip_stats(&s_stats) != 0) s_stats.npools = 0;
    lwipstats_format(s_text, sizeof(s_text), &s_stats);
    return 0;
}

int lwipstats_create(void)
{
    mkdir(LWIPSTATS_DIR, 0755);
    render();
    int fd = open(LWIPSTATS_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    ssize_t n = write(fd, s_text, sizeof(s_text));
    close(fd);
    return n == (ssize_t)sizeof(s_text) ? 0 : -EIO;
}

void lwipstats_publish(void)
{
    render();
    int fd = open(LWIPSTATS_FILE, O_WRONLY);
    if (fd < 0) return;
    ssize_t n = write(fd, s_text, sizeof(s_text));
    (void)n;
    close(fd);
}

#endif
