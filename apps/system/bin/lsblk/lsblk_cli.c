#include "lsblk_cli.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DISKS 12
#define MAX_COLS  14
#define CELL_MAX  40

typedef struct {
    char     name[16];
    bool     part;
    bool     last;          /* the last partition of its disk */
    unsigned maj, min;
    unsigned rm, ro;
    uint64_t bytes;
    char     model[16];
    char     mount[24];
    char     fstype[12];
    char     label[16];
    unsigned fat;
    bool     space;
    uint64_t total, freeb;
} disk_t;

enum { C_NAME, C_MAJMIN, C_RM, C_SIZE, C_RO, C_TYPE, C_MOUNTPOINTS, C_MOUNTPOINT, C_MODEL, C_FSTYPE,
       C_FSVER, C_LABEL, C_FSAVAIL, C_FSUSE, C_COUNT };

static const struct {
    char name[12];
    bool right;
} s_cols[C_COUNT] = {
    [C_NAME] = { "NAME", false },               [C_MAJMIN] = { "MAJ:MIN", false },
    [C_RM] = { "RM", true },                    [C_SIZE] = { "SIZE", true },
    [C_RO] = { "RO", true },                    [C_TYPE] = { "TYPE", false },
    [C_MOUNTPOINTS] = { "MOUNTPOINTS", false }, [C_MOUNTPOINT] = { "MOUNTPOINT", false },
    [C_MODEL] = { "MODEL", false },             [C_FSTYPE] = { "FSTYPE", false },
    [C_FSVER] = { "FSVER", false },             [C_LABEL] = { "LABEL", false },
    [C_FSAVAIL] = { "FSAVAIL", true },          [C_FSUSE] = { "FSUSE%", true },
};

static const uint8_t s_default[] = { C_NAME, C_MAJMIN, C_RM, C_SIZE, C_RO, C_TYPE, C_MOUNTPOINTS };
static const uint8_t s_fs[] = { C_NAME, C_FSTYPE, C_FSVER, C_LABEL, C_FSAVAIL, C_FSUSE, C_MOUNTPOINTS };

static disk_t s_disk[MAX_DISKS];
static int    s_n;
static bool   s_bytes;

/* ----- reading ----- */

static int attr(const lsblk_env_t *e, const char *dir, const char *file, char *buf, size_t n)
{
    char path[80];
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    int len = e->read(e->ctx, path, buf, n);
    if (len < 0) {
        buf[0] = '\0';
        return -1;
    }
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == ' ')) buf[--len] = '\0';
    return len;
}

/* The mount point and type of /dev/<name> in /proc/mounts. */
static void find_mount(const char *mounts, disk_t *d)
{
    char dev[24];
    int  n = snprintf(dev, sizeof(dev), "/dev/%s ", d->name);
    for (const char *p = mounts; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        if (strncmp(p, dev, (size_t)n) != 0) continue;
        if (sscanf(p + n, "%23s %11s", d->mount, d->fstype) == 2) return;
        d->mount[0] = d->fstype[0] = '\0';
    }
}

static void add(const lsblk_env_t *e, const char *dir, const char *name, bool part, const char *mounts)
{
    if (s_n >= MAX_DISKS) return;
    disk_t *d = &s_disk[s_n];
    char    text[24];
    memset(d, 0, sizeof(*d));
    if (attr(e, dir, "size", text, sizeof(text)) < 0) return;
    d->bytes = (uint64_t)strtoul(text, NULL, 10) * 512u;
    snprintf(d->name, sizeof(d->name), "%s", name);
    d->part = part;
    if (attr(e, dir, "dev", text, sizeof(text)) > 0) {
        char *colon;
        d->maj = (unsigned)strtoul(text, &colon, 10);
        d->min = *colon ? (unsigned)strtoul(colon + 1, NULL, 10) : 0;
    }
    if (attr(e, dir, "removable", text, sizeof(text)) > 0) d->rm = text[0] != '0';
    if (attr(e, dir, "ro", text, sizeof(text)) > 0) d->ro = text[0] != '0';
    if (!part) attr(e, dir, "device/name", d->model, sizeof(d->model));
    find_mount(mounts, d);
    if (d->mount[0]) d->space = e->space(e->ctx, d->mount, &d->total, &d->freeb) == 0;
    if (part && strncmp(name, "mmcblk", 6) == 0) {
        e->card(e->ctx, &d->fat, d->label, sizeof(d->label));
        if (d->fat && !d->fstype[0]) snprintf(d->fstype, sizeof(d->fstype), "vfat");
    }
    s_n++;
}

static void collect(const lsblk_env_t *e)
{
    static char mounts[768];
    if (e->read(e->ctx, "/proc/mounts", mounts, sizeof(mounts)) < 0) mounts[0] = '\0';
    s_n = 0;
    char disk[16], sub[24], dir[48];
    for (int i = 0; e->entry(e->ctx, "/sys/block", i, disk, sizeof(disk)); i++) {
        snprintf(dir, sizeof(dir), "/sys/block/%s", disk);
        add(e, dir, disk, false, mounts);
        int parts = 0;
        for (int j = 0; e->entry(e->ctx, dir, j, sub, sizeof(sub)); j++) {
            if (strncmp(sub, disk, strlen(disk)) != 0) continue;
            char pdir[72];
            snprintf(pdir, sizeof(pdir), "%s/%s", dir, sub);
            add(e, pdir, sub, true, mounts);
            parts++;
        }
        if (parts && s_n) s_disk[s_n - 1].last = true;
    }
}

/* ----- the table ----- */

/* 29.7G, 24K, 512B: one decimal, rounded, none when it is 0. */
static void size_text(uint64_t bytes, char *out, size_t n)
{
    if (s_bytes) {
        snprintf(out, n, "%llu", (unsigned long long)bytes);
        return;
    }
    static const char unit[] = "BKMGT";
    unsigned i = 0;
    while (i < 4 && bytes >> (10 * (i + 1))) i++;
    unsigned shift  = 10 * i;
    unsigned whole  = (unsigned)(bytes >> shift);
    unsigned tenths = 0;
    if (i) {
        uint64_t rest = bytes & (((uint64_t)1 << shift) - 1);
        tenths = (unsigned)((rest * 10 + ((uint64_t)1 << (shift - 1))) >> shift);
        if (tenths == 10) {
            whole++;
            tenths = 0;
        }
    }
    if (tenths) snprintf(out, n, "%u.%u%c", whole, tenths, unit[i]);
    else snprintf(out, n, "%u%c", whole, unit[i]);
}

static void cell(const disk_t *d, int col, char *out)
{
    out[0] = '\0';
    switch (col) {
    case C_NAME:   snprintf(out, CELL_MAX, "%s%s", d->part ? d->last ? "`-" : "|-" : "", d->name); break;
    case C_MAJMIN: snprintf(out, CELL_MAX, "%3u:%-3u", d->maj, d->min); break;
    case C_RM:     snprintf(out, CELL_MAX, "%u", d->rm); break;
    case C_SIZE:   size_text(d->bytes, out, CELL_MAX); break;
    case C_RO:     snprintf(out, CELL_MAX, "%u", d->ro); break;
    case C_TYPE:   snprintf(out, CELL_MAX, "%s", d->part ? "part" : "disk"); break;
    case C_MOUNTPOINT:
    case C_MOUNTPOINTS: snprintf(out, CELL_MAX, "%s", d->mount); break;
    case C_MODEL:  snprintf(out, CELL_MAX, "%s", d->model); break;
    case C_FSTYPE: snprintf(out, CELL_MAX, "%s", d->fstype); break;
    case C_FSVER:  if (d->fat) snprintf(out, CELL_MAX, "FAT%u", d->fat); break;
    case C_LABEL:  snprintf(out, CELL_MAX, "%s", d->label); break;
    case C_FSAVAIL: if (d->space) size_text(d->freeb, out, CELL_MAX); break;
    case C_FSUSE: {
        uint32_t total = (uint32_t)(d->total >> 10), used = total - (uint32_t)(d->freeb >> 10);
        while (total > 0x1000000u) {      /* so that used * 100 fits */
            total >>= 1;
            used >>= 1;
        }
        if (d->space && total) snprintf(out, CELL_MAX, "%u%%", (unsigned)((used * 100u + total / 2) / total));
        break;
    }
    default: break;
    }
}

static void put(const lsblk_env_t *e, const char *text, int width, bool right, bool last)
{
    static char   line[200];
    static size_t at;
    size_t room = sizeof(line) - at;
    int    n;
    if (last && !right) n = snprintf(line + at, room, "%s\n", text);
    else if (right) n = snprintf(line + at, room, "%*s%c", width, text, last ? '\n' : ' ');
    else n = snprintf(line + at, room, "%-*s ", width, text);
    at = n > 0 && (size_t)n < room ? at + (size_t)n : sizeof(line) - 1;
    if (!last) return;
    at = 0;
    e->out(e->ctx, line);
}

static bool wanted(const disk_t *d, const char *only)
{
    return !only || strcmp(d->name, only) == 0 ||
           (d->part && strncmp(d->name, only, strlen(only)) == 0);
}

static void table(const lsblk_env_t *e, const uint8_t *cols, int ncols, bool headings, const char *only)
{
    int  width[MAX_COLS];
    char text[CELL_MAX];
    for (int c = 0; c < ncols; c++) {
        width[c] = headings ? (int)strlen(s_cols[cols[c]].name) : 0;
        if (cols[c] == C_SIZE && !s_bytes && width[c] < 6) width[c] = 6;
        for (int i = 0; i < s_n; i++) {
            if (!wanted(&s_disk[i], only)) continue;
            cell(&s_disk[i], cols[c], text);
            if ((int)strlen(text) > width[c]) width[c] = (int)strlen(text);
        }
    }
    for (int c = 0; headings && c < ncols; c++)
        put(e, s_cols[cols[c]].name, width[c], s_cols[cols[c]].right, c == ncols - 1);
    for (int i = 0; i < s_n; i++) {
        if (!wanted(&s_disk[i], only)) continue;
        for (int c = 0; c < ncols; c++) {
            cell(&s_disk[i], cols[c], text);
            put(e, text, width[c], s_cols[cols[c]].right, c == ncols - 1);
        }
    }
}

/* ----- the command line ----- */

static int refuse(const lsblk_env_t *e, const char *fmt, const char *what)
{
    char msg[96];
    snprintf(msg, sizeof(msg), fmt, what);
    e->err(e->ctx, msg);
    return LSBLK_EXIT_FAIL;
}

/* The columns of "NAME,size,..." into cols: how many, or -1 with the unknown one reported. */
static int parse_cols(const lsblk_env_t *e, const char *list, uint8_t *cols)
{
    int n = 0;
    do {
        char   word[16] = "";
        size_t len = strcspn(list, ",");
        for (size_t i = 0; i < len && i < sizeof(word) - 1; i++)
            word[i] = list[i] >= 'a' && list[i] <= 'z' ? (char)(list[i] - 'a' + 'A') : list[i];
        int c = 0;
        while (c < C_COUNT && strcmp(s_cols[c].name, word) != 0) c++;
        if (c == C_COUNT || n == MAX_COLS) {
            refuse(e, "unknown column: %s", word);
            return -1;
        }
        cols[n++] = (uint8_t)c;
        list += len;
    } while (*list++ == ',');
    return n;
}

int lsblk_run(const lsblk_env_t *e, int argc, char **argv)
{
    uint8_t     cols[MAX_COLS];
    int         ncols    = sizeof(s_default);
    bool        headings = true;
    const char *only     = NULL;
    memcpy(cols, s_default, sizeof(s_default));
    s_bytes = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            if (only) return refuse(e, "%s", LSBLK_USAGE);
            only = a;
            continue;
        }
        if (a[1] == '-') return refuse(e, "%s is not supported", a);
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'b') s_bytes = true;
            else if (*f == 'n') headings = false;
            else if (*f == 'f') {
                ncols = sizeof(s_fs);
                memcpy(cols, s_fs, sizeof(s_fs));
            } else if (*f == 'o') {
                ncols = parse_cols(e, f[1] ? f + 1 : i + 1 < argc ? argv[++i] : "", cols);
                if (ncols < 0) return LSBLK_EXIT_FAIL;
                break;
            } else {
                char opt[2] = { *f, '\0' };
                return refuse(e, "-%s is not supported", opt);
            }
        }
    }

    collect(e);
    if (only) {
        const char *name = strncmp(only, "/dev/", 5) == 0 ? only + 5 : only;
        bool found = false;
        for (int i = 0; i < s_n; i++) found |= strcmp(s_disk[i].name, name) == 0;
        if (!found) {
            refuse(e, "%s: not a block device", only);
            return LSBLK_EXIT_NODEV;
        }
        only = name;
    }
    table(e, cols, ncols, headings, only);
    return 0;
}
