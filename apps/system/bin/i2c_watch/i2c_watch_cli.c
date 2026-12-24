#include "i2c_watch_cli.h"

#include <errno.h>
#include <string.h>

static int num(const char *s, uint32_t max, uint8_t *out)
{
    uint32_t v;
    if (i2ct_parse_num(s, max, &v) != 0) return -EINVAL;
    *out = (uint8_t)v;
    return 0;
}

static int addr_num(const char *s, uint8_t *out)
{
    uint32_t v;
    if (i2ct_parse_num(s, I2CT_ADDR_MAX, &v) != 0 || v < I2CT_ADDR_MIN) return -EINVAL;
    *out = (uint8_t)v;
    return 0;
}

static int reg_num(const char *s, int reg16, uint16_t *out)
{
    uint32_t v;
    if (i2ct_parse_num(s, reg16 ? 0xFFFF : 255, &v) != 0) return -EINVAL;
    *out = (uint16_t)v;
    return 0;
}

int i2cw_parse(int argc, char **argv, i2cw_args_t *a)
{
    char *v[8 + I2CT_MAX_BYTES];
    int n = 0;
    uint32_t t;

    memset(a, 0, sizeof(*a));
    a->count = 1;
    a->interval_ms = I2CW_WATCH_INTERVAL_DEFAULT_MS;
    a->seconds = I2CW_WATCH_SECONDS_DEFAULT;
    if (argc < 1 || argc > (int)(sizeof(v) / sizeof(v[0]))) return -EINVAL;
    for (int i = 0; i < argc; i++) {
        if (i >= 1 && strcmp(argv[i], "-w16") == 0) { a->reg16 = 1; continue; }
        v[n++] = argv[i];
    }
    argc = n;
    argv = v;

    if (argc < 3 || argc > 7) return -EINVAL;
    if (num(argv[1], I2CT_BUS_MAX, &a->bus) || addr_num(argv[2], &a->addr)) return -EINVAL;
    if (argc > 3) {
        if (reg_num(argv[3], a->reg16, &a->reg)) return -EINVAL;
        a->has_reg = 1;
    } else if (a->reg16) {
        return -EINVAL;
    }
    if (argc > 4 && (num(argv[4], I2CT_MAX_BYTES, &a->count) || a->count == 0)) return -EINVAL;
    if (argc > 5) {
        if (i2ct_parse_num(argv[5], I2CW_WATCH_INTERVAL_MAX_MS, &t) || t == 0) return -EINVAL;
        a->interval_ms = (uint16_t)t;
    }
    if (argc > 6) {
        if (i2ct_parse_num(argv[6], I2CW_WATCH_SECONDS_MAX, &t) || t == 0) return -EINVAL;
        a->seconds = (uint16_t)t;
    }
    return 0;
}
