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

int i2c_cli_parse(int argc, char **argv, i2c_args_t *a)
{
    memset(a, 0, sizeof(*a));
    if (argc < 2) return -EINVAL;

    if (strcmp(argv[1], "scan") == 0) {
        a->cmd = I2C_CMD_SCAN;
        if (argc > 3) return -EINVAL;
        return argc == 3 ? num(argv[2], I2C_CLI_BUS_MAX, &a->bus) : 0;
    }
    if (strcmp(argv[1], "read") == 0) {
        a->cmd = I2C_CMD_READ;
        a->count = 1;
        if (argc < 5 || argc > 6) return -EINVAL;
        if (num(argv[2], I2C_CLI_BUS_MAX, &a->bus) || addr_num(argv[3], &a->addr) ||
            num(argv[4], 255, &a->reg)) return -EINVAL;
        if (argc == 6 && (num(argv[5], I2C_CLI_MAX_BYTES, &a->count) || a->count == 0))
            return -EINVAL;
        return 0;
    }
    if (strcmp(argv[1], "write") == 0) {
        a->cmd = I2C_CMD_WRITE;
        if (argc < 5 || argc - 5 > I2C_CLI_MAX_BYTES) return -EINVAL;
        if (num(argv[2], I2C_CLI_BUS_MAX, &a->bus) || addr_num(argv[3], &a->addr) ||
            num(argv[4], 255, &a->reg)) return -EINVAL;
        for (int i = 5; i < argc; i++)
            if (num(argv[i], 255, &a->data[a->nbytes++])) return -EINVAL;
        return 0;
    }
    return -EINVAL;
}
