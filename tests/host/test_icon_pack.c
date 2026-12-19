/*
 * The icon pack reader (sdk/image/libicon_pack.c, libicon_pack_blit.c) over packs
 * built here: every entry found at its bytes, absent names refused, each defect
 * making the pack absent, an icon of a pack blitted exactly as the same .dr file,
 * and one open for a whole redraw.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "duneos/icon_pack.h"
#include "duneos/image.h"
#include "tassert.h"

#define DIR_NAME  "t_icon_pack.d"
#define PACK_PATH DIR_NAME "/" ICON_PACK_FILE
#define FILE_PATH DIR_NAME "/one.dr"
#define MAX_PACK  (1 << 17)

static struct { int x, y, w, h; uint32_t sum; } s_blit[64];
static int s_nblit;

void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{
    (void)c;
    if (s_nblit < 64) {
        uint32_t sum = 2166136261u;
        for (int i = 0; i < w * h; i++) sum = (sum ^ px[i]) * 16777619u;
        s_blit[s_nblit].x = x; s_blit[s_nblit].y = y;
        s_blit[s_nblit].w = w; s_blit[s_nblit].h = h; s_blit[s_nblit].sum = sum;
    }
    s_nblit++;
}

static int s_dummy;
#define G ((gfx_ctx_t *)&s_dummy)

typedef struct { char name[ICON_PACK_NAME_LEN]; int size; } spec_t;

static uint8_t s_img[MAX_PACK];   /* the pack under test */
static size_t  s_len;
static spec_t  s_spec[64];
static int     s_n;

static void image_of(const spec_t *sp, uint8_t *out)
{
    unsigned n = icon_pack_dr_len((unsigned)sp->size);
    uint8_t seed = (uint8_t)(sp->name[0] * 31 + sp->size);
    out[0] = 0x2E; out[1] = 0xD1;
    out[2] = (uint8_t)sp->size; out[3] = 0; out[4] = (uint8_t)sp->size; out[5] = 0;
    out[6] = 1; out[7] = 0;
    for (unsigned i = 8; i < n; i++) out[i] = (uint8_t)(seed + i * 7);
}

static void seal(void)
{
    uint8_t *e = s_img + ICON_PACK_HEADER_SIZE;
    uint32_t cnt = icon_pack_get16(s_img + 8);
    icon_pack_put32(s_img + 12, (uint32_t)s_len);
    uint32_t sum = icon_pack_check_add(ICON_PACK_CHECK_INIT, s_img, 16);
    sum = icon_pack_check_add(sum, e, cnt * ICON_PACK_ENTRY_SIZE);
    icon_pack_put32(s_img + 16, sum);
}

static int cmp_spec(const void *a, const void *b)
{
    const spec_t *x = a, *y = b;
    int c = strcmp(x->name, y->name);
    return c ? c : x->size - y->size;
}

/* s_n specs, sorted, into s_img. */
static void build(void)
{
    qsort(s_spec, (size_t)s_n, sizeof s_spec[0], cmp_spec);
    uint32_t first = ICON_PACK_HEADER_SIZE + (uint32_t)s_n * ICON_PACK_ENTRY_SIZE;
    uint32_t at = first;
    memset(s_img, 0, sizeof s_img);
    icon_pack_hdr_t h = { ICON_PACK_VERSION, ICON_PACK_ENTRY_SIZE, (uint16_t)s_n, 0, 0 };
    icon_pack_hdr_put(s_img, &h);
    for (int i = 0; i < s_n; i++) {
        uint8_t *e = s_img + ICON_PACK_HEADER_SIZE + i * ICON_PACK_ENTRY_SIZE;
        memcpy(e, s_spec[i].name, ICON_PACK_NAME_LEN);
        icon_pack_put16(e + ICON_PACK_NAME_LEN, (uint16_t)s_spec[i].size);
        icon_pack_put32(e + ICON_PACK_NAME_LEN + 4, at);
        image_of(&s_spec[i], s_img + at);
        at += icon_pack_dr_len((unsigned)s_spec[i].size);
    }
    s_len = at;
    seal();
}

static void add(const char *name, int size)
{
    memset(&s_spec[s_n], 0, sizeof s_spec[0]);
    snprintf(s_spec[s_n].name, ICON_PACK_NAME_LEN, "%s", name);
    s_spec[s_n++].size = size;
}

static void put_file(const char *path, const void *data, size_t n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write(fd, data, n) != (ssize_t)n) { perror(path); exit(2); }
    close(fd);
}

static void write_pack(void) { put_file(PACK_PATH, s_img, s_len); }

static bool whole(void)
{
    icon_pack_hdr_t h;
    int fd = open(PACK_PATH, O_RDONLY);
    bool ok = fd >= 0 && icon_pack_check(fd, true, &h) == 0;
    if (fd >= 0) close(fd);
    return ok;
}

static bool light(void)
{
    icon_pack_hdr_t h;
    int fd = open(PACK_PATH, O_RDONLY);
    bool ok = fd >= 0 && icon_pack_check(fd, false, &h) == 0;
    if (fd >= 0) close(fd);
    return ok;
}

static void ref_of(char *out, const char *name, int size)
{
    snprintf(out, 96, DIR_NAME "/" ICON_PACK_FILE "#%d:%s", size, name);
}

static bool find(const char *name, int size, uint32_t *off)
{
    icon_pack_hdr_t h;
    int fd = open(PACK_PATH, O_RDONLY);
    bool ok = fd >= 0 && icon_pack_check(fd, true, &h) == 0 &&
              icon_pack_find(fd, &h, name, size, off) == 0;
    if (fd >= 0) close(fd);
    return ok;
}

static void test_every_entry_is_found_at_its_bytes(int count)
{
    char name[32];
    uint32_t off;

    s_n = 0;
    for (int i = 0; i < count; i++) {
        snprintf(name, sizeof name, "icon_%02d", i * 2 + 1);
        add(name, 4 + (i % 3) * 2);
    }
    build();
    write_pack();
    CHECK(whole());
    for (int i = 0; i < s_n; i++) {
        uint8_t want[512];
        CHECK(find(s_spec[i].name, s_spec[i].size, &off));
        image_of(&s_spec[i], want);
        CHECK(memcmp(s_img + off, want, icon_pack_dr_len((unsigned)s_spec[i].size)) == 0);
    }
    CHECK(!find("a", 4, &off));                       /* before the first */
    CHECK(!find("icon_02", 4, &off));                 /* between two */
    CHECK(!find("zzz", 4, &off));                     /* after the last */
    CHECK(!find(s_spec[0].name, s_spec[0].size + 1, &off));   /* the name at another size */
}

static void test_each_defect_makes_the_pack_absent(void)
{
    char ref[96];
    uint8_t good[MAX_PACK];
    size_t good_len;

    s_n = 0;
    add("alpha", 4); add("alpha", 6); add("beta", 4); add("gamma", 6);
    build();
    memcpy(good, s_img, s_len);
    good_len = s_len;
    ref_of(ref, "beta", 4);

    for (int d = 0; d < 11; d++) {
        memcpy(s_img, good, good_len);
        s_len = good_len;
        uint8_t *e1 = s_img + ICON_PACK_HEADER_SIZE + ICON_PACK_ENTRY_SIZE;
        bool light_catches = false;
        switch (d) {
        case 0: s_img[0] ^= 1; light_catches = true; break;                       /* magic */
        case 1: s_img[4] = 9; seal(); light_catches = true; break;                /* version */
        case 2: s_img[6] = 36; seal(); light_catches = true; break;               /* entry size */
        case 3: s_len -= 3; light_catches = true; break;                          /* shorter */
        case 4: s_img[s_len] = 0; s_len += 5; light_catches = true; break;        /* longer */
        case 5: s_img[ICON_PACK_HEADER_SIZE + 2] ^= 1; break;                      /* table check */
        case 6: {                                                                 /* unsorted */
            uint8_t t[ICON_PACK_ENTRY_SIZE];
            memcpy(t, e1, sizeof t);
            memcpy(e1, e1 + ICON_PACK_ENTRY_SIZE, sizeof t);
            memcpy(e1 + ICON_PACK_ENTRY_SIZE, t, sizeof t);
            seal();
            break;
        }
        case 7: icon_pack_put32(e1 + ICON_PACK_NAME_LEN + 4, (uint32_t)s_len - 4); seal(); break;
        case 8: icon_pack_put32(e1 + ICON_PACK_NAME_LEN + 4, 8); seal(); break;    /* inside the table */
        case 9: memcpy(e1, s_img + ICON_PACK_HEADER_SIZE, ICON_PACK_ENTRY_SIZE);   /* a duplicate */
                seal(); break;
        default: icon_pack_put16(e1 + ICON_PACK_NAME_LEN, 0); seal(); break;      /* size 0 */
        }
        write_pack();
        CHECK(!whole());
        CHECK(light() == !light_catches);
        icon_pack_end();
        CHECK(!icon_pack_has(ref));
        icon_pack_end();
    }
    memcpy(s_img, good, good_len);
    s_len = good_len;
    write_pack();
    CHECK(icon_pack_has(ref));
    icon_pack_end();
}

static void test_a_pack_icon_blits_like_the_file(void)
{
    char ref[96];
    uint8_t one[512];

    s_n = 0;
    add("a", 6); add("b", 6); add("b", 8); add("c", 6);
    build();
    write_pack();
    for (int i = 0; i < s_n; i++) {
        image_of(&s_spec[i], one);
        put_file(FILE_PATH, one, icon_pack_dr_len((unsigned)s_spec[i].size));
        s_nblit = 0;
        CHECK_INT(duneos_image_blit_dr_over(G, 3, 5, FILE_PATH, 0x1234), 0);
        int file_n = s_nblit;
        struct { int x, y, w, h; uint32_t sum; } want[64];
        memcpy(want, s_blit, sizeof want);

        s_nblit = 0;
        ref_of(ref, s_spec[i].name, s_spec[i].size);
        CHECK(icon_pack_has(ref));
        CHECK_INT(icon_pack_blit(G, 3, 5, ref, 0x1234), 0);
        icon_pack_end();
        CHECK_INT(s_nblit, file_n);
        CHECK(memcmp(want, s_blit, sizeof(s_blit[0]) * (size_t)(file_n < 64 ? file_n : 64)) == 0);
    }
    CHECK_INT(icon_pack_blit(G, 0, 0, "nope/none.dr", 0), -1);
    ref_of(ref, "absent", 6);
    CHECK(icon_pack_blit(G, 0, 0, ref, 0) != 0);
    icon_pack_end();
}

static void test_a_redraw_opens_the_pack_once(void)
{
    char ref[96];
    unsigned before;

    s_n = 0;
    add("a", 6); add("a", 8); add("b", 6); add("b", 8); add("c", 6);
    build();
    write_pack();
    before = icon_pack_opens();
    for (int i = 0; i < 5; i++) {
        const spec_t *sp = &s_spec[i];
        ref_of(ref, sp->name, sp->size);
        CHECK(icon_pack_has(ref));
        CHECK_INT(icon_pack_blit(G, 0, 0, ref, 0), 0);
    }
    icon_pack_end();
    CHECK_INT(5 + (int)(icon_pack_opens() - before), 1);     /* the carousel counts each draw */

    for (int i = 0; i < 5; i++) {                  /* resolved: only the light check */
        ref_of(ref, s_spec[i].name, s_spec[i].size);
        CHECK_INT(icon_pack_blit(G, 0, 0, ref, 0), 0);
    }
    icon_pack_end();
    CHECK_INT(10 + (int)(icon_pack_opens() - before), 2);
}

static void resolve_all_match_the_table(void)
{
    char ref[96];

    for (int i = 0; i < s_n; i++) {
        uint32_t want, got;
        ref_of(ref, s_spec[i].name, s_spec[i].size);
        CHECK(find(s_spec[i].name, s_spec[i].size, &want));
        int fd = icon_pack_ref_open(ref, &got);
        CHECK(fd >= 0 && got == want);
        icon_pack_ref_done(fd);
    }
    icon_pack_end();
}

/* The offsets found are kept across redraws, every size of a name at once, and are
 * dropped the moment another pack is in use. */
static void test_the_offset_cache_follows_the_pack_in_use(void)
{
    char name[8];

    s_n = 0;
    for (int i = 0; i < 8; i++) {                      /* 24 entries: more than the cache holds */
        snprintf(name, sizeof name, "n%d", i);
        add(name, 6); add(name, 8); add(name, 10);
    }
    build();
    write_pack();
    for (int pass = 0; pass < 3; pass++) resolve_all_match_the_table();

    s_n = 0;
    add("0", 6);                                       /* sorts first: every offset moves */
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "n%d", i);
        add(name, 6); add(name, 8); add(name, 10);
    }
    build();
    write_pack();
    for (int pass = 0; pass < 2; pass++) resolve_all_match_the_table();
}

int main(void)
{
    mkdir(DIR_NAME, 0755);
    test_every_entry_is_found_at_its_bytes(1);
    test_every_entry_is_found_at_its_bytes(2);
    test_every_entry_is_found_at_its_bytes(45);
    test_each_defect_makes_the_pack_absent();
    test_a_pack_icon_blits_like_the_file();
    test_a_redraw_opens_the_pack_once();
    test_the_offset_cache_follows_the_pack_in_use();
    unlink(PACK_PATH);
    unlink(FILE_PATH);
    rmdir(DIR_NAME);
    return t_report("test_icon_pack");
}
