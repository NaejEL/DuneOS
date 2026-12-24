#include "duneos/abort_report.h"

#include <string.h>

static const char HEX[] = "0123456789abcdef";

typedef struct {
    char  *out;
    size_t cap;
    size_t len;
} sink_t;

static void put_c(sink_t *s, char c)
{
    if (s->len + 1 < s->cap) s->out[s->len++] = c;
}

static void put_s(sink_t *s, const char *str)
{
    for (; *str; str++) put_c(s, *str);
}

static void put_u(sink_t *s, uint32_t v)
{
    char tmp[10];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n) put_c(s, tmp[--n]);
}

static void put_x(sink_t *s, uint32_t v)
{
    put_s(s, "0x");
    for (int shift = 28; shift >= 0; shift -= 4) put_c(s, HEX[(v >> shift) & 0xfu]);
}

static void put_text(sink_t *s, const char *text, size_t max)
{
    size_t i = 0;
    for (; i < max && text[i]; i++) {
        unsigned char c = (unsigned char)text[i];
        put_c(s, c >= 0x20 && c < 0x7f ? (char)c : '?');
    }
    if (i == max && text[i]) put_s(s, "...");
}

static size_t finish(sink_t *s)
{
    if (s->cap) s->out[s->len] = '\0';
    return s->len;
}

static bool in_ram(const duneos_abort_info_t *in, uint32_t sp)
{
    return sp >= in->ram_lo + 16u && sp < in->ram_hi && (sp & 3u) == 0;
}

size_t duneos_abort_line(const duneos_abort_info_t *in, duneos_abort_walk_fn walk,
                         void *wctx, int line, char *out, size_t cap)
{
    if (!cap) return 0;
    if (cap > DUNEOS_ABORT_LINE_MAX) cap = DUNEOS_ABORT_LINE_MAX;
    sink_t s = { out, cap, 0 };

    if (line == 0) {
        if (in->text) {
            put_s(&s, "abort: ");
            put_text(&s, in->text, DUNEOS_ABORT_TEXT_MAX);
        } else {
            put_s(&s, "kernel exception cause=");
            put_u(&s, in->cause);
            put_s(&s, " pc=");
            put_x(&s, in->pc);
            put_s(&s, " vaddr=");
            put_x(&s, in->vaddr);
        }
    } else if (line == 1) {
        put_s(&s, "task=");
        if (in->task) put_text(&s, in->task, 24);
        else put_s(&s, "?");
        put_s(&s, " core=");
        put_u(&s, (uint32_t)in->core);
    } else if (line == 2) {
        put_s(&s, "bt:");
        duneos_abort_frame_t f = { in->pc, in->sp };
        for (int i = 0; i < DUNEOS_ABORT_FRAMES; i++) {
            put_c(&s, ' ');
            put_x(&s, f.pc);
            if (i + 1 == DUNEOS_ABORT_FRAMES || !walk || !in_ram(in, f.sp) ||
                !walk(wctx, &f))
                break;
        }
    } else {
        return 0;
    }
    return finish(&s);
}
