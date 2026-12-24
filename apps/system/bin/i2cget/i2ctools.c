#include "i2ctools.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

int i2ct_parse_num(const char *s, uint32_t max, uint32_t *out)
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

int i2ct_reg_bytes(uint16_t reg, int reg16, uint8_t out[2])
{
    if (!reg16) { out[0] = (uint8_t)reg; return 1; }
    out[0] = (uint8_t)(reg >> 8);
    out[1] = (uint8_t)reg;
    return 2;
}

typedef struct { int yes, all, argi; } flags_t;

/* The messages, one string per command with its own text only, so a call site passes an index
 * and no pointer, and a command carries no message of another. Each main sets s_tab. */
enum { M_FLAG, M_USAGE, M_BUS, M_ADDR_NAN, M_ADDR_RANGE, M_DATA, M_YES, M_OPEN, M_COMMON_N };
enum { M_PEC = M_COMMON_N, M_MODE_S, M_MODE, M_MODE_N };
enum { M_LEN_I = M_MODE_N, M_BLOCK, M_NEED_LEN, M_NEED_REG, M_READ };
enum { M_MANY_ARGS = M_MODE_N, M_C_VALUE, M_NEED_VALUE, M_WRITE };
enum { M_SUFFIX = M_COMMON_N, M_DESC, M_MANY_MSGS, M_LEN_MAX, M_NO_ADDR, M_MANY_DATA,
       M_FEW_DATA, M_READ_DATA, M_SEND };

#define MSGS_COMMON \
    "%s: option -%c is not supported\n" "\0" \
    "usage: %s\n" "\0" \
    "Error: Invalid bus number!\n" "\0" \
    "Error: Chip address is not a number!\n" "\0" \
    "Error: Chip address out of range (0x%02x-0x%02x)!\n" "\0" \
    "Error: Invalid data '%s' (0-%u)!\n" "\0" \
    "%s: use -y (interactive confirmation not supported)\n" "\0" \
    "Error: Could not open file `/dev/i2c-%d': %s\n" "\0"
#define MSGS_MODE \
    "%s: the 'p' (PEC) suffix is not supported\n" "\0" \
    "%s: mode 's' (SMBus block) is not supported\n" "\0" \
    "Error: Unsupported mode '%s'!\n" "\0"

static const char TAB_GET[] = MSGS_COMMON MSGS_MODE
    "Error: LENGTH is only for mode i\n" "\0"
    "Error: Block length invalid (1-%d)!\n" "\0"
    "Error: mode i needs a LENGTH (1-%d)\n" "\0"
    "Error: mode %c needs a DATA-ADDRESS\n" "\0"
    "Error: Read failed\n" "\0";
static const char TAB_SET[] = MSGS_COMMON MSGS_MODE
    "Error: Too many arguments!\n" "\0"
    "i2cset: mode c takes no VALUE\n" "\0"
    "i2cset: mode %c needs a VALUE\n" "\0"
    "Error: Write failed\n" "\0";
static const char TAB_XFER[] = MSGS_COMMON
    "i2ctransfer: the '%c' suffix is not supported\n" "\0"
    "Error: Invalid message description '%s'!\n" "\0"
    "Error: Too many messages (max %d)!\n" "\0"
    "Error: Invalid length in '%s' (max %d)!\n" "\0"
    "Error: No chip address given in the first message!\n" "\0"
    "Error: Too many data bytes for message %d!\n" "\0"
    "Error: Too few data bytes for message %d!\n" "\0"
    "Error: A read message takes no data (message %d)!\n" "\0"
    "Error: Sending messages failed: %s\n" "\0";
static const char *s_tab;

static void errm(const i2ct_io_t *io, int m, ...)
{
    const char *f = s_tab;
    char buf[160];
    va_list ap;
    int k = m;
    while (k--) f += strlen(f) + 1;
    va_start(ap, m);
    vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    io->err(io->ctx, buf);
}

/* -f -y -a, bundled or apart, up to the first word that is not a flag. Any other flag is refused
 * by name. */
static int parse_flags(const char *tool, int argc, char **argv, flags_t *f, const i2ct_io_t *io)
{
    int i = 1;
    f->yes = f->all = 0;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        for (const char *c = s + 1; *c; c++) {
            if (*c == 'y') f->yes = 1;
            else if (*c == 'a') f->all = 1;
            else if (*c != 'f') {
                errm(io, M_FLAG, tool, *c);
                return -1;
            }
        }
    }
    f->argi = i;
    return 0;
}

static int usage(const i2ct_io_t *io, const char *text)
{
    errm(io, M_USAGE, text);
    return 1;
}

static int bus_of(const char *s, int *bus, const i2ct_io_t *io)
{
    uint32_t v;
    if (i2ct_parse_num(s, I2CT_BUS_MAX, &v) != 0) {
        errm(io, M_BUS);
        return -1;
    }
    *bus = (int)v;
    return 0;
}

static int addr_of(const char *s, int all, uint16_t *addr, const i2ct_io_t *io)
{
    uint32_t v, lo = all ? 0x00 : I2CT_ADDR_MIN, hi = all ? 0x7f : I2CT_ADDR_MAX;
    if (i2ct_parse_num(s, 0xffff, &v) != 0) {
        errm(io, M_ADDR_NAN);
        return -1;
    }
    if (v < lo || v > hi) {
        errm(io, M_ADDR_RANGE, (unsigned)lo, (unsigned)hi);
        return -1;
    }
    *addr = (uint16_t)v;
    return 0;
}

static int byte_of(const char *s, uint32_t max, uint32_t *v, const i2ct_io_t *io)
{
    if (i2ct_parse_num(s, max, v) == 0) return 0;
    errm(io, M_DATA, s, (unsigned)max);
    return -1;
}

static int confirm(const char *tool, const flags_t *f, const i2ct_io_t *io)
{
    if (f->yes) return 0;
    errm(io, M_YES, tool);
    return -1;
}

static int open_bus(int bus, const i2ct_io_t *io)
{
    int rc = io->open_bus(io->ctx, bus);
    if (rc < 0)
        errm(io, M_OPEN, bus, strerror(-rc));
    return rc < 0 ? -1 : 0;
}

static void put_bytes(const i2ct_io_t *io, const uint8_t *b, int n)
{
    char line[I2CT_MAX_BYTES * 5 + 2];
    int o = 0;
    for (int i = 0; i < n; i++)
        o += snprintf(line + o, sizeof line - (size_t)o, i ? " 0x%02x" : "0x%02x", b[i]);
    line[o++] = '\n';
    line[o] = '\0';
    io->out(io->ctx, line);
}

/* A mode word: one of `ok`, no PEC suffix, no SMBus block. Refusals say which. */
static int mode_of(const char *tool, const char *s, const char *ok, char *mode, const i2ct_io_t *io)
{
    if (s[0] && s[1] == 'p' && !s[2] && strchr(ok, s[0])) {
        errm(io, M_PEC, tool);
        return -1;
    }
    if (s[0] && !s[1] && strchr(ok, s[0])) { *mode = s[0]; return 0; }
    if (s[0] == 's' && !s[1])
        errm(io, M_MODE_S, tool);
    else
        errm(io, M_MODE, s);
    return -1;
}

#define I2CGET_USAGE "i2cget [-f] [-y] [-a] I2CBUS CHIP-ADDRESS [DATA-ADDRESS [MODE [LENGTH]]]"

int i2cget_main(int argc, char **argv, const i2ct_io_t *io)
{
    flags_t f;
    s_tab = TAB_GET;
    if (parse_flags("i2cget", argc, argv, &f, io) != 0) return 1;
    int n = argc - f.argi;
    if (n < 2 || n > 5) return usage(io, I2CGET_USAGE);

    int bus;
    uint16_t addr;
    if (bus_of(argv[f.argi], &bus, io) != 0 || addr_of(argv[f.argi + 1], f.all, &addr, io) != 0)
        return 1;

    uint32_t reg = 0, len = 1;
    char mode = 'b';
    if (n >= 3 && byte_of(argv[f.argi + 2], 255, &reg, io) != 0) return 1;
    if (n >= 4 && mode_of("i2cget", argv[f.argi + 3], "bwci", &mode, io) != 0) return 1;
    if (mode == 'w') len = 2;
    if (n == 5) {
        if (mode != 'i') { errm(io, M_LEN_I); return 1; }
        if (i2ct_parse_num(argv[f.argi + 4], I2CT_MAX_BYTES, &len) != 0 || len == 0) {
            errm(io, M_BLOCK, I2CT_MAX_BYTES);
            return 1;
        }
    } else if (mode == 'i') {
        errm(io, M_NEED_LEN, I2CT_MAX_BYTES);
        return 1;
    }
    if (n < 3 && mode != 'b') { errm(io, M_NEED_REG, mode); return 1; }
    if (confirm("i2cget", &f, io) != 0 || open_bus(bus, io) != 0) return 1;

    uint8_t r = (uint8_t)reg, data[I2CT_MAX_BYTES];
    struct i2c_msg m[2] = {
        { .addr = addr, .flags = 0,        .len = 1,           .buf = &r },
        { .addr = addr, .flags = I2C_M_RD, .len = (uint16_t)len, .buf = data },
    };
    int rc;
    if (mode == 'c') {
        rc = io->xfer(io->ctx, &m[0], 1);
        if (rc == 0) rc = io->xfer(io->ctx, &m[1], 1);
    } else if (n < 3) {
        rc = io->xfer(io->ctx, &m[1], 1);
    } else {
        rc = io->xfer(io->ctx, m, 2);
    }
    if (rc != 0) { errm(io, M_READ); return 2; }

    if (mode == 'w') {
        char w[16];
        snprintf(w, sizeof w, "0x%04x\n", (unsigned)(data[0] | data[1] << 8));
        io->out(io->ctx, w);
    } else {
        put_bytes(io, data, (int)len);
    }
    return 0;
}

#define I2CSET_USAGE "i2cset [-f] [-y] [-a] I2CBUS CHIP-ADDRESS DATA-ADDRESS [VALUE]... [MODE]"

int i2cset_main(int argc, char **argv, const i2ct_io_t *io)
{
    flags_t f;
    s_tab = TAB_SET;
    if (parse_flags("i2cset", argc, argv, &f, io) != 0) return 1;
    int n = argc - f.argi;
    if (n < 3) return usage(io, I2CSET_USAGE);

    char mode = 0;
    const char *last = argv[argc - 1];
    if ((last[0] >= 'a' && last[0] <= 'z') || (last[0] >= 'A' && last[0] <= 'Z')) {
        if (mode_of("i2cset", last, "bwci", &mode, io) != 0) return 1;
        n--;
        if (n < 3) return usage(io, I2CSET_USAGE);
    }
    int nvalues = n - 3;
    if (!mode) mode = nvalues == 0 ? 'c' : 'b';

    int bus;
    uint16_t addr;
    uint32_t reg, v[I2CT_MAX_BYTES];
    if (bus_of(argv[f.argi], &bus, io) != 0 || addr_of(argv[f.argi + 1], f.all, &addr, io) != 0 ||
        byte_of(argv[f.argi + 2], 255, &reg, io) != 0)
        return 1;
    if (nvalues > I2CT_MAX_BYTES || (nvalues > 1 && mode != 'i')) {
        errm(io, M_MANY_ARGS);
        return 1;
    }
    if ((mode == 'c' && nvalues != 0) || (mode != 'c' && nvalues == 0)) {
        if (mode == 'c') errm(io, M_C_VALUE);
        else errm(io, M_NEED_VALUE, mode);
        return 1;
    }
    for (int i = 0; i < nvalues; i++)
        if (byte_of(argv[f.argi + 3 + i], mode == 'w' ? 0xffff : 255, &v[i], io) != 0) return 1;
    if (confirm("i2cset", &f, io) != 0 || open_bus(bus, io) != 0) return 1;

    uint8_t buf[1 + I2CT_MAX_BYTES];
    unsigned len = 1;
    buf[0] = (uint8_t)reg;
    if (mode == 'w') {
        buf[len++] = (uint8_t)v[0];
        buf[len++] = (uint8_t)(v[0] >> 8);
    } else {
        for (int i = 0; i < nvalues; i++) buf[len++] = (uint8_t)v[i];
    }
    struct i2c_msg m = { .addr = addr, .flags = 0, .len = (uint16_t)len, .buf = buf };
    if (io->xfer(io->ctx, &m, 1) != 0) { errm(io, M_WRITE); return 1; }
    return 0;
}

#define I2CTRANSFER_USAGE "i2ctransfer [-f] [-y] [-a] I2CBUS {r|w}LENGTH[@ADDRESS] [DATA]..."

/* A data byte: a number, optionally ended by `=`, which repeats it to the end of the message.
 * The suffixes `+`, `-` and `p` are refused by name. */
static int data_byte(const char *s, uint8_t *out, int *fill, const i2ct_io_t *io)
{
    char t[8];
    size_t l = strlen(s);
    *fill = 0;
    if (l > 1 && (s[l - 1] == '+' || s[l - 1] == '-' || s[l - 1] == 'p')) {
        errm(io, M_SUFFIX, s[l - 1]);
        return -1;
    }
    if (l > 1 && s[l - 1] == '=') { *fill = 1; l--; }
    if (l >= sizeof t) { errm(io, M_DATA, s, 255u); return -1; }
    memcpy(t, s, l);
    t[l] = '\0';
    uint32_t v;
    if (byte_of(t, 255, &v, io) != 0) return -1;
    *out = (uint8_t)v;
    return 0;
}

int i2ctransfer_main(int argc, char **argv, const i2ct_io_t *io)
{
    flags_t f;
    s_tab = TAB_XFER;
    if (parse_flags("i2ctransfer", argc, argv, &f, io) != 0) return 1;
    int i = f.argi;
    if (argc - i < 2) return usage(io, I2CTRANSFER_USAGE);

    int bus;
    if (bus_of(argv[i++], &bus, io) != 0) return 1;

    struct i2c_msg m[I2CT_MAX_MSGS];
    uint8_t pool[I2CT_MAX_MSGS * I2CT_MAX_BYTES], *at = pool;
    int nm = 0, have_addr = 0;
    uint16_t addr = 0;

    while (i < argc) {
        const char *d = argv[i++];
        if ((d[0] != 'r' && d[0] != 'w') || d[1] < '0' || d[1] > '9') {
            errm(io, M_DESC, d);
            return 1;
        }
        if (nm == I2CT_MAX_MSGS) { errm(io, M_MANY_MSGS, I2CT_MAX_MSGS); return 1; }

        char num[8];
        size_t nl = strcspn(d + 1, "@");
        uint32_t len = 0;
        if (nl < sizeof num) {
            memcpy(num, d + 1, nl);
            num[nl] = '\0';
        }
        if (nl >= sizeof num || i2ct_parse_num(num, I2CT_MAX_BYTES, &len) != 0 ||
            (d[0] == 'r' && len == 0)) {
            errm(io, M_LEN_MAX, d, I2CT_MAX_BYTES);
            return 1;
        }
        if (d[1 + nl] == '@') {
            if (addr_of(d + nl + 2, f.all, &addr, io) != 0) return 1;
            have_addr = 1;
        } else if (!have_addr) {
            errm(io, M_NO_ADDR);
            return 1;
        }

        m[nm].addr = addr;
        m[nm].flags = d[0] == 'r' ? I2C_M_RD : 0;
        m[nm].len = (uint16_t)len;
        m[nm].buf = at;
        if (d[0] == 'w') {
            uint32_t got = 0;
            int fill = 0;
            while (i < argc && argv[i][0] >= '0' && argv[i][0] <= '9') {
                if (got == len) { errm(io, M_MANY_DATA, nm + 1); return 1; }
                if (data_byte(argv[i++], &at[got], &fill, io) != 0) return 1;
                got++;
                if (fill) { for (; got < len; got++) at[got] = at[got - 1]; break; }
            }
            if (got != len) { errm(io, M_FEW_DATA, nm + 1); return 1; }
        } else if (i < argc && argv[i][0] >= '0' && argv[i][0] <= '9') {
            errm(io, M_READ_DATA, nm + 1);
            return 1;
        }
        at += len;
        nm++;
    }

    if (confirm("i2ctransfer", &f, io) != 0 || open_bus(bus, io) != 0) return 1;
    int rc = io->xfer(io->ctx, m, (unsigned)nm);
    if (rc != 0) {
        errm(io, M_SEND, strerror(-rc));
        return 1;
    }
    for (int k = 0; k < nm; k++)
        if (m[k].flags & I2C_M_RD) put_bytes(io, m[k].buf, m[k].len);
    return 0;
}
