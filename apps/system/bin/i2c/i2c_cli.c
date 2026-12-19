#include "i2c_cli.h"

#include <errno.h>
#include <string.h>

int i2c_cli_parse_num(const char *s, uint32_t max, uint32_t *out)
{
    if (!s || !*s) return -EINVAL;
    uint32_t base = 10, v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    if (!*s) return -EINVAL;
    for (; *s; s++) {
        uint32_t d;
        if (*s >= '0' && *s <= '9')                    d = (uint32_t)(*s - '0');
        else if (base == 16 && *s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (base == 16 && *s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else return -EINVAL;
        if (d > max || v > (max - d) / base) return -EINVAL;
        v = v * base + d;
    }
    *out = v;
    return 0;
}

static int num(const char *s, uint32_t max, uint8_t *out)
{
    uint32_t v;
    if (i2c_cli_parse_num(s, max, &v) != 0) return -EINVAL;
    *out = (uint8_t)v;
    return 0;
}

static int addr_num(const char *s, uint8_t *out)
{
    uint32_t v;
    if (i2c_cli_parse_num(s, I2C_CLI_ADDR_MAX, &v) != 0 || v < I2C_CLI_ADDR_MIN) return -EINVAL;
    *out = (uint8_t)v;
    return 0;
}

int i2c_cli_reg_bytes(uint16_t reg, int reg16, uint8_t out[2])
{
    if (!reg16) { out[0] = (uint8_t)reg; return 1; }
    out[0] = (uint8_t)(reg >> 8);
    out[1] = (uint8_t)reg;
    return 2;
}

static int reg_num(const char *s, int reg16, uint16_t *out)
{
    uint32_t v;
    if (i2c_cli_parse_num(s, reg16 ? 0xFFFF : 255, &v) != 0) return -EINVAL;
    *out = (uint16_t)v;
    return 0;
}

static int bus_addr(char **argv, i2c_args_t *a)
{
    if (num(argv[2], I2C_CLI_BUS_MAX, &a->bus) || addr_num(argv[3], &a->addr)) return -EINVAL;
    return 0;
}

static int parse_watch(int argc, char **argv, i2c_args_t *a)
{
    uint32_t v;
    a->count = 1;
    a->interval_ms = I2C_CLI_WATCH_INTERVAL_DEFAULT_MS;
    a->seconds = I2C_CLI_WATCH_SECONDS_DEFAULT;
    if (argc < 4 || argc > 8 || bus_addr(argv, a)) return -EINVAL;
    if (argc > 4) {
        if (reg_num(argv[4], a->reg16, &a->reg)) return -EINVAL;
        a->has_reg = 1;
    } else if (a->reg16) {
        return -EINVAL;
    }
    if (argc > 5 && (num(argv[5], I2C_CLI_MAX_BYTES, &a->count) || a->count == 0)) return -EINVAL;
    if (argc > 6) {
        if (i2c_cli_parse_num(argv[6], I2C_CLI_WATCH_INTERVAL_MAX_MS, &v) || v == 0) return -EINVAL;
        a->interval_ms = (uint16_t)v;
    }
    if (argc > 7) {
        if (i2c_cli_parse_num(argv[7], I2C_CLI_WATCH_SECONDS_MAX, &v) || v == 0) return -EINVAL;
        a->seconds = (uint16_t)v;
    }
    return 0;
}

int i2c_cli_parse(int argc, char **argv, i2c_args_t *a)
{
    char *v[8 + I2C_CLI_MAX_BYTES];
    int n = 0;

    memset(a, 0, sizeof(*a));
    if (argc < 2 || argc > (int)(sizeof(v) / sizeof(v[0]))) return -EINVAL;
    for (int i = 0; i < argc; i++) {
        if (i >= 2 && strcmp(argv[i], "-w16") == 0) { a->reg16 = 1; continue; }
        v[n++] = argv[i];
    }
    argc = n;
    argv = v;

    if (strcmp(argv[1], "scan") == 0) {
        a->cmd = I2C_CMD_SCAN;
        if (a->reg16 || argc > 3) return -EINVAL;
        return argc == 3 ? num(argv[2], I2C_CLI_BUS_MAX, &a->bus) : 0;
    }
    if (strcmp(argv[1], "read") == 0) {
        a->cmd = I2C_CMD_READ;
        a->count = 1;
        if (argc < 5 || argc > 6) return -EINVAL;
        if (bus_addr(argv, a) || reg_num(argv[4], a->reg16, &a->reg)) return -EINVAL;
        if (argc == 6 && (num(argv[5], I2C_CLI_MAX_BYTES, &a->count) || a->count == 0))
            return -EINVAL;
        return 0;
    }
    if (strcmp(argv[1], "write") == 0) {
        a->cmd = I2C_CMD_WRITE;
        if (argc < 5 || argc - 5 > I2C_CLI_MAX_BYTES) return -EINVAL;
        if (bus_addr(argv, a) || reg_num(argv[4], a->reg16, &a->reg)) return -EINVAL;
        for (int i = 5; i < argc; i++)
            if (num(argv[i], 255, &a->data[a->nbytes++])) return -EINVAL;
        return 0;
    }
    if (strcmp(argv[1], "watch") == 0) {
        a->cmd = I2C_CMD_WATCH;
        return parse_watch(argc, argv, a);
    }
    return -EINVAL;
}
