/*
 * See theme_model.h. The reader under test is the shipped ui_themes.c, textually
 * included below with its file and heap calls redirected.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "theme_model.h"

#define MODEL_FD 1000

#define UI_THEME_ROW(n, bg_, panel_, fg_, muted_, accent_, line_, vif_, bar_, pct_, \
                     shadow_, c0, c1, c2, c3, c4, c5, c6, c7)                       \
    { .name = n, .bg = bg_, .panel = panel_, .fg = fg_, .fg_muted = muted_,         \
      .accent = accent_, .line = line_, .vif = vif_, .bar = bar_, .bar_pct = pct_,  \
      .shadow = shadow_, .cat = { c0, c1, c2, c3, c4, c5, c6, c7 } },

static const ui_theme_def_t k_table[] = {
#include "duneos/ui_themes_table.h"
};

#undef UI_THEME_ROW

static const uint8_t *s_img;
static size_t         s_len, s_pos;
static unsigned       s_mallocs, s_opens;

void theme_model_set(const uint8_t *img, size_t len)
{
    s_img = img;
    s_len = len;
}

size_t theme_model_image(uint8_t *out, size_t cap, uint8_t version, const ui_theme_def_t *extra)
{
    ui_themes_header_t hdr = { .version = version,
                               .count = (uint8_t)(theme_model_table_count() + (extra ? 1 : 0)),
                               .record_size = sizeof(ui_theme_def_t) };
    memcpy(hdr.magic, UI_THEMES_MAGIC, UI_THEMES_MAGIC_LEN);
    size_t n = sizeof hdr + (size_t)hdr.count * sizeof(ui_theme_def_t);
    if (n > cap) return 0;
    memcpy(out, &hdr, sizeof hdr);
    memcpy(out + sizeof hdr, k_table, sizeof k_table);
    if (extra) memcpy(out + sizeof hdr + sizeof k_table, extra, sizeof *extra);
    return n;
}

void theme_model_use_table(void)
{
    static uint8_t img[THEME_MODEL_IMAGE_MAX];
    theme_model_set(img, theme_model_image(img, sizeof img, UI_THEMES_VERSION, NULL));
}

int      theme_model_table_count(void) { return (int)(sizeof k_table / sizeof k_table[0]); }
unsigned theme_model_mallocs(void)     { return s_mallocs; }
unsigned theme_model_opens(void)       { return s_opens; }

static int model_open(const char *path, int flags, ...)
{
    (void)flags;
    if (!s_img || strcmp(path, UI_THEMES_PATH) != 0) {
        errno = ENOENT;
        return -1;
    }
    s_pos = 0;
    s_opens++;
    return MODEL_FD;
}

static ssize_t model_read(int fd, void *buf, size_t n)
{
    if (fd != MODEL_FD) return -1;
    size_t left = s_pos < s_len ? s_len - s_pos : 0;
    if (n > left) n = left;
    memcpy(buf, s_img + s_pos, n);
    s_pos += n;
    return (ssize_t)n;
}

static int model_close(int fd) { return fd == MODEL_FD ? 0 : -1; }

void *model_malloc(size_t n) { s_mallocs++; return malloc(n); }
void *model_calloc(size_t n, size_t m) { s_mallocs++; return calloc(n, m); }
void *model_realloc(void *p, size_t n) { s_mallocs++; return realloc(p, n); }

#include <fcntl.h>
#include <unistd.h>

#undef open
#undef read
#undef close
#undef malloc
#undef calloc
#undef realloc
#define open    model_open
#define read    model_read
#define close   model_close
#define malloc  model_malloc
#define calloc  model_calloc
#define realloc model_realloc

#include "../../sdk/ui/ui_themes.c"

#undef open
#undef read
#undef close
#undef malloc
#undef calloc
#undef realloc
