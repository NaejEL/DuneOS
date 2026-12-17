/*
 * libui — decoded icon pixels kept in RAM. See <duneos/ui_icon_cache.h>.
 */

#include "duneos/ui_icon_cache.h"
#include "duneos/ui_cache_cfg.h"

#ifndef UI_NO_PIXEL_CACHES

#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DR_HEADER_BYTES 8
#define DR_MAGIC        0xD12Eu
#define DR_FMT_RGB565   0u
#define THEME_NAME_MAX  32
#define ITEM_NONE       (-1)
#define MAX_CLASSES     8

typedef struct {
    int      item;
    uint32_t stamp;
    bool     absent;   /* the file was asked for and could not be used: asked once */
} slot_t;

struct ui_icon_cache {
    char      theme[THEME_NAME_MAX];
    int       n_classes;
    int       per_size;
    int       size[MAX_CLASSES];
    size_t    px_off[MAX_CLASSES];   /* first slot's pixels, in uint16_t units */
    uint32_t  clock;
    unsigned  opens;
    slot_t   *slots;                 /* n_classes * per_size, class-major */
    uint16_t *px;
};

static int classes_of(const int *sizes, int n, int out[MAX_CLASSES])
{
    int k = 0;
    for (int i = 0; i < n && sizes; i++) {
        bool seen = sizes[i] <= 0;
        for (int j = 0; j < k; j++) seen = seen || out[j] == sizes[i];
        if (!seen && k < MAX_CLASSES) out[k++] = sizes[i];
    }
    return k;
}

static size_t slot_px(int size)
{
    return (size_t)size * (size_t)size;
}

size_t ui_icon_cache_bytes(const int *sizes, int n_sizes, int per_size)
{
    int cls[MAX_CLASSES];
    int k = classes_of(sizes, n_sizes, cls);
    if (k == 0 || per_size <= 0) return 0;
    size_t px = 0;
    for (int i = 0; i < k; i++) px += (size_t)per_size * slot_px(cls[i]);
    return sizeof(struct ui_icon_cache) + (size_t)k * (size_t)per_size * sizeof(slot_t) +
           px * sizeof(uint16_t);
}

ui_icon_cache_t *ui_icon_cache_new(const int *sizes, int n_sizes, int per_size)
{
    int cls[MAX_CLASSES];
    int k = classes_of(sizes, n_sizes, cls);
    size_t total = ui_icon_cache_bytes(sizes, n_sizes, per_size);
    if (total == 0) return NULL;

    ui_icon_cache_t *c = malloc(total);
    if (!c) return NULL;
    memset(c, 0, sizeof(*c));
    c->n_classes = k;
    c->per_size  = per_size;
    c->slots     = (slot_t *)(c + 1);
    c->px        = (uint16_t *)(c->slots + (size_t)k * (size_t)per_size);
    size_t off = 0;
    for (int i = 0; i < k; i++) {
        c->size[i]   = cls[i];
        c->px_off[i] = off;
        off += (size_t)per_size * slot_px(cls[i]);
    }
    ui_icon_cache_reset(c);
    return c;
}

void ui_icon_cache_reset(ui_icon_cache_t *c)
{
    if (!c) return;
    for (int i = 0; i < c->n_classes * c->per_size; i++) {
        c->slots[i].item  = ITEM_NONE;
        c->slots[i].stamp = 0;
        c->slots[i].absent = false;
    }
}

static bool read_full(int fd, void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

static bool load(ui_icon_cache_t *c, const char *path, int size, uint16_t *dst)
{
    c->opens++;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    uint16_t hdr[DR_HEADER_BYTES / 2];
    bool ok = read_full(fd, hdr, sizeof hdr) && hdr[0] == DR_MAGIC &&
              hdr[3] == DR_FMT_RGB565 && hdr[1] == size && hdr[2] == size &&
              read_full(fd, dst, slot_px(size) * sizeof(uint16_t));
    close(fd);
    return ok;
}

/* The slot to fill: a free one, else the one used longest ago. */
static int victim_of(const slot_t *base, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (base[i].item == ITEM_NONE) return i;
        if (base[i].stamp < base[v].stamp) v = i;
    }
    return v;
}

const uint16_t *ui_icon_cache_get(ui_icon_cache_t *c, const char *theme, int item,
                                  int size, const char *path)
{
    if (!c || !theme || !path || item < 0) return NULL;
    int cls = -1;
    for (int i = 0; i < c->n_classes; i++)
        if (c->size[i] == size) cls = i;
    if (cls < 0) return NULL;

    if (strncmp(c->theme, theme, sizeof c->theme - 1) != 0) {
        ui_icon_cache_reset(c);
        strncpy(c->theme, theme, sizeof c->theme - 1);
        c->theme[sizeof c->theme - 1] = '\0';
    }

    slot_t *base = c->slots + (size_t)cls * (size_t)c->per_size;
    uint16_t *px = c->px + c->px_off[cls];
    for (int i = 0; i < c->per_size; i++) {
        if (base[i].item != item) continue;
        base[i].stamp = ++c->clock;
        return base[i].absent ? NULL : px + slot_px(size) * (size_t)i;
    }

    int v = victim_of(base, c->per_size);
    uint16_t *dst = px + slot_px(size) * (size_t)v;
    bool ok = load(c, path, size, dst);
    base[v].item   = item;
    base[v].stamp  = ++c->clock;
    base[v].absent = !ok;
    return ok ? dst : NULL;
}

unsigned ui_icon_cache_opens(const ui_icon_cache_t *c) { return c ? c->opens : 0; }

#endif /* UI_NO_PIXEL_CACHES */
