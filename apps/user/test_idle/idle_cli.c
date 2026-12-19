#include "idle_cli.h"

#include <errno.h>
#include <string.h>

const char IDLE_USAGE[] = "usage: test_idle [ms] [sleep|recv|select]";

static int parse_ms(const char *s, uint32_t *out)
{
    if (*s == '\0') return -EINVAL;
    uint32_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        v = v * 10u + (uint32_t)(*s - '0');
        if (v > IDLE_MAX_MS) return -EINVAL;
    }
    *out = v;
    return 0;
}

int idle_parse(int argc, char **argv, idle_opts_t *out)
{
    out->ms = IDLE_DEFAULT_MS;
    out->mode = IDLE_SLEEP;
    if (argc > 3) return -EINVAL;
    if (argc >= 2 && parse_ms(argv[1], &out->ms) != 0) return -EINVAL;
    if (argc == 3) {
        if (strcmp(argv[2], "sleep") == 0)       out->mode = IDLE_SLEEP;
        else if (strcmp(argv[2], "recv") == 0)   out->mode = IDLE_RECV;
        else if (strcmp(argv[2], "select") == 0) out->mode = IDLE_SELECT;
        else return -EINVAL;
    }
    return 0;
}

uint32_t idle_next_chunk(uint32_t remaining_ms)
{
    return remaining_ms < IDLE_CHUNK_MS ? remaining_ms : IDLE_CHUNK_MS;
}
