#include "idle_cli.h"

#include <errno.h>
#include <string.h>

const char IDLE_USAGE[] = "usage: test_idle [ms] [sleep|recv|select] | sock <ms> | spawn <n> <ms>";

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

static int parse_count(const char *s, uint32_t *out)
{
    uint32_t v;
    if (parse_ms(s, &v) != 0 || v < 1 || v > IDLE_MAX_CHILDREN) return -EINVAL;
    *out = v;
    return 0;
}

int idle_parse(int argc, char **argv, idle_opts_t *out)
{
    out->ms = IDLE_DEFAULT_MS;
    out->mode = IDLE_SLEEP;
    out->children = 0;
    if (argc >= 2 && strcmp(argv[1], "sock") == 0) {
        out->mode = IDLE_SOCK;
        return argc == 3 ? parse_ms(argv[2], &out->ms) : -EINVAL;
    }
    if (argc >= 2 && strcmp(argv[1], "spawn") == 0) {
        out->mode = IDLE_SPAWN;
        if (argc != 4) return -EINVAL;
        if (parse_count(argv[2], &out->children) != 0) return -EINVAL;
        return parse_ms(argv[3], &out->ms);
    }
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
