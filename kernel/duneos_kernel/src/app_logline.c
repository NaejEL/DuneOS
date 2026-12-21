#include "duneos/app_logline.h"

#include <string.h>

void duneos_logline_init(duneos_logline_t *l)
{
    l->len = 0;
    l->cut = 0;
}

void duneos_logline_flush(duneos_logline_t *l, duneos_logline_emit_fn emit, void *ctx)
{
    if (l->len == 0) return;
    if (l->cut) {
        memcpy(l->buf + l->len, "...", 3);
        l->len += 3;
    }
    l->buf[l->len] = '\0';
    emit(ctx, l->buf);
    l->len = 0;
    l->cut = 0;
}

void duneos_logline_push(duneos_logline_t *l, const char *data, size_t len,
                         duneos_logline_emit_fn emit, void *ctx)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (c == '\n' || c == '\r') {
            duneos_logline_flush(l, emit, ctx);
        } else if (l->len < DUNEOS_LOGLINE_MAX && !l->cut) {
            l->buf[l->len++] = c;
        } else {
            l->cut = 1;
        }
    }
}

int duneos_logline_write_fd(int fd, int has_slot, int has_child)
{
    return (fd == 2 && has_slot && !has_child) ? 1 : fd;
}
