/*
 * apps/system/bin/edit/edit_save.c — the atomic replace, driven through a fake
 * filesystem that can behave like FatFS (rename onto an existing file is
 * -EEXIST) or like LittleFS (it replaces), and can die after any call.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "edit_save.h"
#include "tassert.h"

#define MAXF 4
#define DATA 9000

typedef struct { char name[64]; char data[DATA]; int len; int used; } ffile_t;

typedef struct {
    ffile_t f[MAXF];
    int fat;             /* rename onto an existing file fails with -EEXIST */
    int calls;           /* filesystem calls made so far                    */
    int die_after;       /* the machine stops after this many calls (-1: never) */
    int dead;
    int fail_call;       /* this call number fails with fail_err (-1: none) */
    int fail_err;
    int short_write;     /* a write returns one byte less than asked        */
    int no_parent;       /* open_w answers -ENOENT                          */
    int fd_file;
    int renames, unlinks, writes, biggest;
} fake_t;

static ffile_t *find(fake_t *fs, const char *name)
{
    for (int i = 0; i < MAXF; i++)
        if (fs->f[i].used && strcmp(fs->f[i].name, name) == 0) return &fs->f[i];
    return NULL;
}

static ffile_t *make(fake_t *fs, const char *name)
{
    ffile_t *e = find(fs, name);
    if (!e) {
        for (int i = 0; i < MAXF && !e; i++) if (!fs->f[i].used) e = &fs->f[i];
        if (!e) return NULL;
        memset(e, 0, sizeof(*e));
        e->used = 1;
        snprintf(e->name, sizeof(e->name), "%s", name);
    }
    return e;
}

/* The gate of every call: counts it, dies when told to, fails when told to. */
static int gate(fake_t *fs)
{
    if (fs->dead) return -EIO;
    fs->calls++;
    if (fs->fail_call == fs->calls) return fs->fail_err;
    return 0;
}

static void after(fake_t *fs)
{
    if (fs->die_after >= 0 && fs->calls >= fs->die_after) fs->dead = 1;
}

static int f_open(void *c, const char *path)
{
    fake_t *fs = c;
    int g = gate(fs);
    if (g) return g;
    if (fs->no_parent) { after(fs); return -ENOENT; }
    ffile_t *e = make(fs, path);
    if (!e) { after(fs); return -ENOSPC; }
    e->len = 0;
    fs->fd_file = (int)(e - fs->f);
    after(fs);
    return 3 + fs->fd_file;
}

static int f_write(void *c, int fd, const void *p, size_t n)
{
    fake_t *fs = c;
    int g = gate(fs);
    if (g) return g;
    ffile_t *e = &fs->f[fd - 3];
    fs->writes++;
    if ((int)n > fs->biggest) fs->biggest = (int)n;
    size_t take = fs->short_write && n > 0 ? n - 1 : n;
    if (e->len + take > DATA) take = (size_t)(DATA - e->len);
    memcpy(e->data + e->len, p, take);
    e->len += (int)take;
    after(fs);
    return (int)take;
}

static int f_close(void *c, int fd)
{
    (void)fd;
    fake_t *fs = c;
    int g = gate(fs);
    if (g) return g;
    after(fs);
    return 0;
}

static int f_rename(void *c, const char *from, const char *to)
{
    fake_t *fs = c;
    int g = gate(fs);
    if (g) return g;
    fs->renames++;
    ffile_t *src = find(fs, from);
    if (!src) { after(fs); return -ENOENT; }
    ffile_t *dst = find(fs, to);
    if (dst && fs->fat) { after(fs); return -EEXIST; }
    if (dst) dst->used = 0;
    snprintf(src->name, sizeof(src->name), "%s", to);
    after(fs);
    return 0;
}

static int f_unlink(void *c, const char *path)
{
    fake_t *fs = c;
    int g = gate(fs);
    if (g) return g;
    fs->unlinks++;
    ffile_t *e = find(fs, path);
    if (e) e->used = 0;
    after(fs);
    return e ? 0 : -ENOENT;
}

static edit_fs_t seam(fake_t *fs)
{
    return (edit_fs_t){ fs, f_open, f_write, f_close, f_rename, f_unlink };
}

static void setup(fake_t *fs, int fat, const char *old)
{
    memset(fs, 0, sizeof(*fs));
    fs->fat = fat;
    fs->die_after = -1;
    fs->fail_call = -1;
    if (old) {
        ffile_t *e = make(fs, "/sd/a.txt");
        e->len = (int)strlen(old);
        memcpy(e->data, old, (size_t)e->len);
    }
}

static int holds(fake_t *fs, const char *name, const char *text)
{
    ffile_t *e = find(fs, name);
    return e && e->len == (int)strlen(text) && memcmp(e->data, text, (size_t)e->len) == 0;
}

static int count_files(fake_t *fs)
{
    int n = 0;
    for (int i = 0; i < MAXF; i++) n += fs->f[i].used;
    return n;
}

static void test_a_normal_save_leaves_only_the_file(void)
{
    for (int fat = 0; fat <= 1; fat++) {
        fake_t fs;
        setup(&fs, fat, "old text");
        edit_fs_t s = seam(&fs);
        int kept = 9;
        CHECK_INT(edit_save(&s, "/sd/a.txt", "new ", 4, "text", 4, &kept), 0);
        CHECK_INT(kept, 0);
        CHECK(holds(&fs, "/sd/a.txt", "new text"));
        CHECK(find(&fs, "/sd/a.txt.tmp") == NULL);
        CHECK_INT(count_files(&fs), 1);
    }
}

static void test_a_new_file_is_created(void)
{
    for (int fat = 0; fat <= 1; fat++) {
        fake_t fs;
        setup(&fs, fat, NULL);
        edit_fs_t s = seam(&fs);
        CHECK_INT(edit_save(&s, "/sd/a.txt", "x", 1, "", 0, NULL), 0);
        CHECK(holds(&fs, "/sd/a.txt", "x"));
        CHECK_INT(count_files(&fs), 1);
    }
}

static void test_fat_unlinks_then_renames_littlefs_does_not(void)
{
    fake_t fs;
    setup(&fs, 1, "old");
    edit_fs_t s = seam(&fs);
    CHECK_INT(edit_save(&s, "/sd/a.txt", "n", 1, "", 0, NULL), 0);
    CHECK_INT(fs.renames, 2);
    CHECK_INT(fs.unlinks, 1);

    setup(&fs, 0, "old");
    CHECK_INT(edit_save(&s, "/sd/a.txt", "n", 1, "", 0, NULL), 0);
    CHECK_INT(fs.renames, 1);
    CHECK_INT(fs.unlinks, 0);
}

/* A crash after each call of the sequence: the text is never gone. */
static void test_a_crash_at_any_step_loses_nothing(void)
{
    const char *old = "OLD OLD OLD";
    const char *neu = "NEW NEW NEW NEW";
    for (int fat = 0; fat <= 1; fat++) {
        int total = 0;
        for (int k = 1; k < 20; k++) {
            fake_t fs;
            setup(&fs, fat, old);
            fs.die_after = k;
            edit_fs_t s = seam(&fs);
            edit_save(&s, "/sd/a.txt", "NEW NEW ", 8, "NEW NEW", 7, NULL);
            if (!fs.dead) { total = k; break; }

            int ok = holds(&fs, "/sd/a.txt", old) || holds(&fs, "/sd/a.txt", neu) ||
                     holds(&fs, "/sd/a.txt.tmp", neu);
            if (!ok) fprintf(stderr, "  lost the text after call %d (fat=%d)\n", k, fat);
            CHECK(ok);
        }
        CHECK(total > 4);   /* the loop really walked the whole sequence */
    }
}

static void test_a_failed_step_returns_the_errno_and_keeps_the_original(void)
{
    /* calls: 1 open, 2..3 write (a, b), 4 close */
    struct { int call; int err; } cases[] = {
        { 1, -EACCES }, { 2, -EIO }, { 3, -ENOSPC }, { 4, -EIO },
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int fat = 0; fat <= 1; fat++) {
            fake_t fs;
            setup(&fs, fat, "old");
            fs.fail_call = cases[i].call;
            fs.fail_err = cases[i].err;
            edit_fs_t s = seam(&fs);
            CHECK_INT(edit_save(&s, "/sd/a.txt", "aa", 2, "bb", 2, NULL), cases[i].err);
            CHECK(holds(&fs, "/sd/a.txt", "old"));
            CHECK(find(&fs, "/sd/a.txt.tmp") == NULL);
        }
    }
}

static void test_a_short_write_is_an_error_and_cleans_up(void)
{
    fake_t fs;
    setup(&fs, 0, "old");
    fs.short_write = 1;
    edit_fs_t s = seam(&fs);
    CHECK_INT(edit_save(&s, "/sd/a.txt", "aaaa", 4, "", 0, NULL), -ENOSPC);
    CHECK(holds(&fs, "/sd/a.txt", "old"));
    CHECK(find(&fs, "/sd/a.txt.tmp") == NULL);
}

static void test_a_missing_parent_creates_nothing(void)
{
    fake_t fs;
    setup(&fs, 0, NULL);
    fs.no_parent = 1;
    edit_fs_t s = seam(&fs);
    CHECK_INT(edit_save(&s, "/sd/nodir/a.txt", "x", 1, "", 0, NULL), -ENOENT);
    CHECK_INT(count_files(&fs), 0);
}

static void test_a_rename_that_fails_keeps_the_original_and_removes_the_temp(void)
{
    fake_t fs;
    setup(&fs, 0, "old");
    fs.fail_call = 5;            /* open, write, write, close, rename */
    fs.fail_err = -EBUSY;
    edit_fs_t s = seam(&fs);
    int kept = 9;
    CHECK_INT(edit_save(&s, "/sd/a.txt", "aa", 2, "bb", 2, &kept), -EBUSY);
    CHECK_INT(kept, 0);
    CHECK(holds(&fs, "/sd/a.txt", "old"));
    CHECK(find(&fs, "/sd/a.txt.tmp") == NULL);
}

static void test_the_fat_window_keeps_the_complete_temp_file(void)
{
    /* open, write, write, close, rename(-EEXIST), unlink, rename */
    fake_t fs;
    setup(&fs, 1, "old");
    fs.fail_call = 7;
    fs.fail_err = -EIO;
    edit_fs_t s = seam(&fs);
    int kept = 0;
    CHECK_INT(edit_save(&s, "/sd/a.txt", "aa", 2, "bb", 2, &kept), -EIO);
    CHECK_INT(kept, 1);
    CHECK(holds(&fs, "/sd/a.txt.tmp", "aabb"));

    setup(&fs, 1, "old");
    fs.fail_call = 6;            /* the unlink of the old file fails */
    fs.fail_err = -EACCES;
    CHECK_INT(edit_save(&s, "/sd/a.txt", "aa", 2, "bb", 2, &kept), -EACCES);
    CHECK_INT(kept, 0);
    CHECK(holds(&fs, "/sd/a.txt", "old"));
    CHECK(find(&fs, "/sd/a.txt.tmp") == NULL);
}

static void test_a_big_buffer_is_written_in_chunks(void)
{
    static char big[EDIT_SAVE_CHUNK * 2 + 10];
    memset(big, 'k', sizeof(big));
    static fake_t fs;
    setup(&fs, 0, NULL);
    edit_fs_t s = seam(&fs);
    CHECK_INT(edit_save(&s, "/sd/a.txt", big, sizeof(big), "", 0, NULL), 0);
    CHECK_INT(fs.writes, 3);
    CHECK(fs.biggest <= EDIT_SAVE_CHUNK);
    CHECK_INT(find(&fs, "/sd/a.txt")->len, (int)sizeof(big));
}

static void test_a_path_too_long_for_the_temp_name_is_refused(void)
{
    fake_t fs;
    setup(&fs, 0, NULL);
    edit_fs_t s = seam(&fs);
    char longp[300];
    memset(longp, 'p', sizeof(longp));
    longp[299] = '\0';
    CHECK_INT(edit_save(&s, longp, "x", 1, "", 0, NULL), -ENAMETOOLONG);
    CHECK_INT(fs.calls, 0);
}

int main(void)
{
    test_a_normal_save_leaves_only_the_file();
    test_a_new_file_is_created();
    test_fat_unlinks_then_renames_littlefs_does_not();
    test_a_crash_at_any_step_loses_nothing();
    test_a_failed_step_returns_the_errno_and_keeps_the_original();
    test_a_short_write_is_an_error_and_cleans_up();
    test_a_missing_parent_creates_nothing();
    test_a_rename_that_fails_keeps_the_original_and_removes_the_temp();
    test_the_fat_window_keeps_the_complete_temp_file();
    test_a_big_buffer_is_written_in_chunks();
    test_a_path_too_long_for_the_temp_name_is_refused();
    return t_report("test_edit_save");
}
