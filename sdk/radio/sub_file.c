/*
 * sub_file — Flipper ".sub" reader/writer. See <duneos/sub_file.h>.
 */

#include "duneos/sub_file.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILETYPE_RAW "Flipper SubGhz RAW File"
#define FILETYPE_KEY "Flipper SubGhz Key File"
#define MODULE_CC1101 "CC1101"

static const struct {
    sub_preset_t preset;
    const char  *canonical;
    const char  *shortname;
    cc1101_mod_t mod;
} PRESETS[] = {
    { SUB_PRESET_OOK_270,  "FuriHalSubGhzPresetOok270Async",     "OOK270",  CC1101_MOD_OOK  },
    { SUB_PRESET_OOK_650,  "FuriHalSubGhzPresetOok650Async",     "OOK650",  CC1101_MOD_OOK  },
    { SUB_PRESET_2FSK_238, "FuriHalSubGhzPreset2FSKDev238Async", "2FSK238", CC1101_MOD_2FSK },
    { SUB_PRESET_2FSK_476, "FuriHalSubGhzPreset2FSKDev476Async", "2FSK476", CC1101_MOD_2FSK },
    { SUB_PRESET_CUSTOM,   "FuriHalSubGhzPresetCustom",          "Custom",  CC1101_MOD_OOK  },
};
#define N_PRESETS (sizeof(PRESETS) / sizeof(PRESETS[0]))

const char *sub_preset_canonical(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].canonical;
    return "";
}

const char *sub_preset_short(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].shortname;
    return "?";
}

int sub_preset_from_name(const char *name, sub_preset_t *out)
{
    if (!name || !out) return -EINVAL;
    for (size_t i = 0; i < N_PRESETS; i++) {
        if (strcmp(name, PRESETS[i].canonical) == 0) {
            *out = PRESETS[i].preset;
            return 0;
        }
    }
    return -ENOTSUP;
}

cc1101_mod_t sub_preset_mod(sub_preset_t preset)
{
    for (size_t i = 0; i < N_PRESETS; i++)
        if (PRESETS[i].preset == preset) return PRESETS[i].mod;
    return CC1101_MOD_OOK;
}

cc1101_rx_preset_t sub_preset_rx(sub_preset_t preset)
{
    switch (preset) {
    case SUB_PRESET_OOK_270:  return CC1101_RX_OOK_270;
    case SUB_PRESET_OOK_650:  return CC1101_RX_OOK_650;
    case SUB_PRESET_2FSK_238: return CC1101_RX_2FSK_238;
    case SUB_PRESET_2FSK_476: return CC1101_RX_2FSK_476;
    case SUB_PRESET_COUNT:
    case SUB_PRESET_CUSTOM:   break;
    }
    return CC1101_RX_PRESET_COUNT;
}

bool sub_is_sub_filename(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 4) return false;
    const char *ext = name + len - 4;
    return (ext[0] == '.' &&
            (ext[1] == 's' || ext[1] == 'S') &&
            (ext[2] == 'u' || ext[2] == 'U') &&
            (ext[3] == 'b' || ext[3] == 'B'));
}

/* ----- parsing ----------------------------------------------------------- */

enum { L_NAME = 0, L_VALUE, L_SKIP };
enum { FT_NONE = 0, FT_RAW, FT_KEY, FT_BAD };
enum {
    F_NONE = 0, F_FILETYPE, F_FREQ, F_PRESET, F_MODULE, F_CDATA, F_PROTO,
    F_BIT, F_KEY, F_TE, F_RAW,
};

static const struct {
    const char *name;
    int         field;
} FIELDS[] = {
    { "Filetype",             F_FILETYPE },
    { "Frequency",            F_FREQ },
    { "Preset",               F_PRESET },
    { "Custom_preset_module", F_MODULE },
    { "Custom_preset_data",   F_CDATA },
    { "Protocol",             F_PROTO },
    { "Bit",                  F_BIT },
    { "Key",                  F_KEY },
    { "TE",                   F_TE },
    { "RAW_Data",             F_RAW },
};

static int field_of(const char *name)
{
    for (size_t i = 0; i < sizeof(FIELDS) / sizeof(FIELDS[0]); i++)
        if (strcmp(name, FIELDS[i].name) == 0) return FIELDS[i].field;
    return F_NONE;
}

static int parse_u32(const char *s, uint32_t *out)
{
    if (!*s) return -EINVAL;
    uint64_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > UINT32_MAX) return -EINVAL;
    }
    *out = (uint32_t)v;
    return 0;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "00 1A ff" -> bytes. Returns the count, or -1 on a malformed token or an
 * overrun of `max`. */
static int parse_hex_bytes(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        int hi = hex_nibble(s[0]);
        int lo = hi < 0 ? -1 : hex_nibble(s[1]);
        if (hi < 0 || lo < 0) return -1;
        if (s[2] != ' ' && s[2] != '\0') return -1;
        if (n >= max) return -1;
        out[n++] = (uint8_t)(hi << 4 | lo);
        s += 2;
    }
    return (int)n;
}

static void copy_bounded(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) { dst[0] = '\0'; return; }
    memcpy(dst, src, n + 1);
}

void sub_parser_init(sub_parser_t *p, sub_meta_t *meta, int32_t *samples,
                     size_t max_samples)
{
    memset(p, 0, sizeof(*p));
    memset(meta, 0, sizeof(*meta));
    p->meta        = meta;
    p->samples     = samples;
    p->max_samples = max_samples;
}

static void raw_token_end(sub_parser_t *p)
{
    if (!p->in_token) return;
    p->in_token = false;
    if (p->token_bad || p->token_digits == 0) {
        p->bad_token = true;
    } else {
        int64_t v = p->token_neg ? -p->token_acc : p->token_acc;
        if (v == 0) {
            p->bad_token = true;
        } else if (!p->samples || p->ns >= p->max_samples) {
            p->overflow = true;
        } else {
            p->samples[p->ns++] = (int32_t)v;
        }
    }
    p->token_neg    = false;
    p->token_bad    = false;
    p->token_digits = 0;
    p->token_acc    = 0;
}

static void raw_char(sub_parser_t *p, char c)
{
    if (c == ' ' || c == '\t') { raw_token_end(p); return; }
    p->in_token = true;
    if (c >= '0' && c <= '9') {
        p->token_digits++;
        p->token_acc = p->token_acc * 10 + (c - '0');
        if (p->token_acc > INT32_MAX) {
            p->token_bad = true;
            p->token_acc = 0;
        }
    } else if (c == '-' && p->token_digits == 0 && !p->token_neg) {
        p->token_neg = true;
    } else {
        p->token_bad = true;
    }
}

static void apply_field(sub_parser_t *p)
{
    sub_meta_t *m = p->meta;
    const char *v = p->value;
    p->value[p->value_len] = '\0';

    switch (p->field) {
    case F_FILETYPE:
        if (strcmp(v, FILETYPE_RAW) == 0) p->filetype = FT_RAW;
        else if (strcmp(v, FILETYPE_KEY) == 0) p->filetype = FT_KEY;
        else p->filetype = FT_BAD;
        break;
    case F_FREQ:
        if (parse_u32(v, &m->frequency_hz) == 0) p->have_freq = true;
        break;
    case F_PRESET:
        if (p->value_trunc) { p->preset_unknown = true; break; }
        copy_bounded(m->preset_name, sizeof(m->preset_name), v);
        if (sub_preset_from_name(v, &m->preset) == 0) p->have_preset = true;
        else p->preset_unknown = true;
        break;
    case F_MODULE:
        copy_bounded(m->custom_module, sizeof(m->custom_module), v);
        break;
    case F_CDATA: {
        int n = p->value_trunc ? -1 : parse_hex_bytes(v, m->custom_data, SUB_CUSTOM_MAX);
        if (n < 0) { p->bad_custom = true; break; }
        m->custom_len = (uint8_t)n;
        p->have_custom_data = true;
        break;
    }
    case F_PROTO:
        if (!p->value_trunc) copy_bounded(m->protocol, sizeof(m->protocol), v);
        break;
    case F_BIT:
        (void)parse_u32(v, &m->bit);
        break;
    case F_KEY: {
        if (p->value_trunc) break;
        copy_bounded(m->key, sizeof(m->key), v);
        int n = parse_hex_bytes(v, m->key_bytes, SUB_KEY_BYTES);
        m->key_len = n > 0 ? (uint8_t)n : 0;
        break;
    }
    case F_TE:
        (void)parse_u32(v, &m->te);
        break;
    default:
        break;
    }
}

static void end_line(sub_parser_t *p)
{
    if (p->line == L_VALUE) {
        if (p->field == F_RAW) raw_token_end(p);
        else apply_field(p);
    }
    p->line      = L_NAME;
    p->name_len  = 0;
    p->value_len = 0;
    p->value_trunc = false;
}

static void feed_char(sub_parser_t *p, char c)
{
    if (c == '\r') return;
    if (c == '\n') { end_line(p); return; }

    switch (p->line) {
    case L_NAME:
        if (c == ':') {
            p->name[p->name_len] = '\0';
            p->field = field_of(p->name);
            p->line  = p->field == F_NONE ? L_SKIP : L_VALUE;
            p->value_len = 0;
            p->value_trunc = false;
        } else if (p->name_len + 1 < sizeof(p->name)) {
            p->name[p->name_len++] = c;
        } else {
            p->line = L_SKIP;
        }
        break;
    case L_VALUE:
        if (p->field == F_RAW) {
            raw_char(p, c);
        } else if (p->value_len == 0 && c == ' ') {
            /* the single space after the colon */
        } else if (p->value_len + 1 < sizeof(p->value)) {
            p->value[p->value_len++] = c;
        } else {
            p->value_trunc = true;
        }
        break;
    default:
        break;
    }
}

void sub_parser_feed(sub_parser_t *p, const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) feed_char(p, buf[i]);
}

int sub_custom_decode(const sub_meta_t *meta, cc1101_reg_t *regs, size_t max,
                      size_t *n_regs, uint8_t patable[CC1101_PATABLE_MAX])
{
    if (!meta || !regs || !n_regs || !patable) return -EINVAL;
    const uint8_t *d = meta->custom_data;
    size_t len = meta->custom_len, i = 0, n = 0;
    for (;;) {
        if (i + 2 > len) return -EINVAL;
        if (d[i] == 0 && d[i + 1] == 0) { i += 2; break; }
        if (d[i] > CC1101_LAST_CONFIG_REG) return -EINVAL;
        if (n >= max) return -E2BIG;
        regs[n].addr = d[i];
        regs[n].val  = d[i + 1];
        n++;
        i += 2;
    }
    if (len - i != CC1101_PATABLE_MAX) return -EINVAL;
    memcpy(patable, d + i, CC1101_PATABLE_MAX);
    *n_regs = n;
    return 0;
}

int sub_parser_finish(sub_parser_t *p, size_t *n_samples)
{
    sub_meta_t *m = p->meta;
    if (n_samples) *n_samples = 0;
    end_line(p);

    if (p->filetype != FT_RAW && p->filetype != FT_KEY) return -EINVAL;
    m->is_raw = (p->filetype == FT_RAW);

    if (!p->have_freq) return -EINVAL;
    uint32_t word;
    if (cc1101_freq_word(CC1101_DEFAULT_XOSC_HZ, m->frequency_hz, &word) < 0)
        return -EINVAL;

    if (p->preset_unknown || !p->have_preset) return -ENOTSUP;

    if (m->preset == SUB_PRESET_CUSTOM) {
        if (p->bad_custom || !p->have_custom_data) return -EINVAL;
        if (strcmp(m->custom_module, MODULE_CC1101) != 0) return -ENOTSUP;
        cc1101_reg_t regs[CC1101_LAST_CONFIG_REG + 1];
        uint8_t      pa[CC1101_PATABLE_MAX];
        size_t       nr;
        int rc = sub_custom_decode(m, regs, sizeof(regs) / sizeof(regs[0]), &nr, pa);
        if (rc < 0) return -EINVAL;
    }

    if (m->is_raw) {
        if (p->bad_token) return -EINVAL;
        if (p->overflow) return -E2BIG;
        if (p->ns == 0) return -EINVAL;
        m->replayable = true;
        if (n_samples) *n_samples = p->ns;
    }
    return 0;
}

int sub_parse(const char *text, size_t len, sub_meta_t *meta,
              int32_t *samples, size_t max_samples, size_t *n_samples)
{
    if (!text || !meta) return -EINVAL;
    sub_parser_t p;
    sub_parser_init(&p, meta, samples, max_samples);
    sub_parser_feed(&p, text, len);
    return sub_parser_finish(&p, n_samples);
}

/* ----- serialising ------------------------------------------------------- */

#define W_BUF 256

typedef struct {
    sub_sink_t sink;
    void      *ctx;
    int        rc;
    size_t     len;
    char       buf[W_BUF];
} writer_t;

static void w_flush(writer_t *w)
{
    if (w->rc == 0 && w->len > 0) w->rc = w->sink(w->ctx, w->buf, w->len);
    w->len = 0;
}

static void w_printf(writer_t *w, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void w_printf(writer_t *w, const char *fmt, ...)
{
    if (w->rc != 0) return;
    char tmp[96];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(tmp)) { w->rc = -EINVAL; return; }
    if (w->len + (size_t)n > W_BUF) w_flush(w);
    memcpy(w->buf + w->len, tmp, (size_t)n);
    w->len += (size_t)n;
}

static void w_hex(writer_t *w, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) w_printf(w, i ? " %02X" : "%02X", b[i]);
}

int sub_serialize_to(const sub_meta_t *meta, const int32_t *samples, size_t n,
                     sub_sink_t sink, void *ctx)
{
    if (!meta || !sink || (meta->is_raw && n > 0 && !samples)) return -EINVAL;

    writer_t w = { .sink = sink, .ctx = ctx };
    const char *proto = meta->protocol[0] ? meta->protocol : (meta->is_raw ? "RAW" : "");

    w_printf(&w, "Filetype: %s\n", meta->is_raw ? FILETYPE_RAW : FILETYPE_KEY);
    w_printf(&w, "Version: 1\n");
    w_printf(&w, "Frequency: %lu\n", (unsigned long)meta->frequency_hz);
    w_printf(&w, "Preset: %s\n", sub_preset_canonical(meta->preset));
    if (meta->preset == SUB_PRESET_CUSTOM) {
        w_printf(&w, "Custom_preset_module: %s\n",
                 meta->custom_module[0] ? meta->custom_module : MODULE_CC1101);
        w_printf(&w, "Custom_preset_data: ");
        w_hex(&w, meta->custom_data, meta->custom_len);
        w_printf(&w, "\n");
    }
    w_printf(&w, "Protocol: %s\n", proto);

    if (meta->is_raw) {
        for (size_t i = 0; i < n; i += SUB_RAW_LINE_VALUES) {
            size_t end = i + SUB_RAW_LINE_VALUES < n ? i + SUB_RAW_LINE_VALUES : n;
            w_printf(&w, "RAW_Data:");
            for (size_t j = i; j < end; j++) w_printf(&w, " %ld", (long)samples[j]);
            w_printf(&w, "\n");
        }
    } else {
        w_printf(&w, "Bit: %lu\n", (unsigned long)meta->bit);
        if (meta->key_len > 0) {
            w_printf(&w, "Key: ");
            w_hex(&w, meta->key_bytes, meta->key_len);
            w_printf(&w, "\n");
        } else {
            w_printf(&w, "Key: %s\n", meta->key);
        }
        if (meta->te > 0) w_printf(&w, "TE: %lu\n", (unsigned long)meta->te);
    }
    w_flush(&w);
    return w.rc;
}

typedef struct {
    char   *out;
    size_t  cap;
    size_t  len;
} buf_sink_t;

static int buf_sink(void *ctx, const char *b, size_t n)
{
    buf_sink_t *s = ctx;
    if (s->len + n + 1 > s->cap) return -ENOSPC;
    memcpy(s->out + s->len, b, n);
    s->len += n;
    s->out[s->len] = '\0';
    return 0;
}

int sub_serialize(const sub_meta_t *meta, const int32_t *samples, size_t n,
                  char *out, size_t cap, size_t *written)
{
    if (!out || cap == 0) return -EINVAL;
    buf_sink_t s = { out, cap, 0 };
    out[0] = '\0';
    int rc = sub_serialize_to(meta, samples, n, buf_sink, &s);
    if (rc < 0) return rc;
    if (written) *written = s.len;
    return 0;
}

/* ----- display helpers --------------------------------------------------- */

int sub_format_meta(const sub_meta_t *meta, char *out, size_t cap)
{
    if (!meta || !out || cap == 0) return -EINVAL;
    uint32_t hz = meta->frequency_hz;
    const char *proto = meta->protocol[0] ? meta->protocol : "?";
    int w = snprintf(out, cap, "%lu.%03lu MHz  %s  %s",
                     (unsigned long)(hz / 1000000u),
                     (unsigned long)(hz % 1000000u / 1000u),
                     sub_preset_short(meta->preset), proto);
    if (w < 0 || (size_t)w >= cap) return -EINVAL;
    return 0;
}
