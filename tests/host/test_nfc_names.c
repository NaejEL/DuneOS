/*
 * test_nfc_names — the saved-list name rules of sdk/nfc/nfc_names.c, over an
 * in-memory file system.
 */

#include <errno.h>
#include <string.h>

#include "duneos/nfc_file.h"
#include "duneos/nfc_names.h"
#include "tassert.h"

#define MAXF 8

typedef struct {
    char name[MAXF][NFC_PATH_MAX];
    int  n;
    int  renames;
} fs_t;

static int fs_exists(void *ctx, const char *path)
{
    fs_t *f = ctx;
    for (int i = 0; i < f->n; i++)
        if (strcmp(f->name[i], path) == 0) return 1;
    return 0;
}

static int fs_rename(void *ctx, const char *from, const char *to)
{
    fs_t *f = ctx;
    for (int i = 0; i < f->n; i++)
        if (strcmp(f->name[i], from) == 0) {
            snprintf(f->name[i], NFC_PATH_MAX, "%s", to);
            f->renames++;
            return 0;
        }
    return -ENOENT;
}

static void add(fs_t *f, const char *path)
{
    snprintf(f->name[f->n++], NFC_PATH_MAX, "%s", path);
}

static void test_sanitize(void)
{
    char out[NFC_NAME_MAX + 1];
    CHECK_INT(nfc_name_sanitize("My Card/../x!", out, sizeof(out)), 7);
    CHECK_STR(out, "MyCardx");
    CHECK_INT(nfc_name_sanitize("a-b_C9", out, sizeof(out)), 6);
    CHECK_STR(out, "a-b_C9");
    CHECK_INT(nfc_name_sanitize("", out, sizeof(out)), -EINVAL);
    CHECK_INT(nfc_name_sanitize("  !! ..", out, sizeof(out)), -EINVAL);
    CHECK_INT(nfc_name_sanitize(NULL, out, sizeof(out)), -EINVAL);

    char longname[80];
    memset(longname, 'a', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    CHECK_INT(nfc_name_sanitize(longname, out, sizeof(out)), NFC_NAME_MAX);
    CHECK_INT(strlen(out), NFC_NAME_MAX);
}

static void test_default(void)
{
    static nfc_dev_t d;
    char out[NFC_NAME_MAX + 1];
    nfc_dev_init(&d, NFC_TYPE_NTAG215);
    d.uid_len = 7;
    static const uint8_t u7[7] = { 0x04, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6 };
    memcpy(d.uid, u7, 7);
    CHECK_INT(nfc_name_default(&d, out, sizeof(out)), 22);
    CHECK_STR(out, "NTAG215_04A1B2C3D4E5F6");
    nfc_dev_init(&d, NFC_TYPE_CLASSIC_1K);
    d.uid_len = 4;
    memcpy(d.uid, u7, 4);
    CHECK_INT(nfc_name_default(&d, out, sizeof(out)), 26);
    CHECK_STR(out, "Mifare_Classic_1K_04A1B2C3");
    nfc_dev_init(&d, NFC_TYPE_UL11);
    d.uid_len = 7;
    memcpy(d.uid, u7, 7);
    CHECK(nfc_name_default(&d, out, sizeof(out)) > 0 && strlen(out) <= NFC_NAME_MAX);
}

static void test_unique(void)
{
    fs_t f = { 0 };
    nfc_names_ops_t ops = { fs_exists, fs_rename, &f };
    char out[NFC_NAME_MAX + 1];
    CHECK_INT(nfc_name_unique(&ops, NFC_DIR, "Card", out, sizeof(out)), 0);
    CHECK_STR(out, "Card");
    add(&f, NFC_DIR "/Card.nfc");
    CHECK_INT(nfc_name_unique(&ops, NFC_DIR, "Card", out, sizeof(out)), 0);
    CHECK_STR(out, "Card_2");
    add(&f, NFC_DIR "/Card_2.nfc");
    CHECK_INT(nfc_name_unique(&ops, NFC_DIR, "Card", out, sizeof(out)), 0);
    CHECK_STR(out, "Card_3");

    char full[NFC_NAME_MAX + 1];
    memset(full, 'z', NFC_NAME_MAX);
    full[NFC_NAME_MAX] = '\0';
    char path[NFC_PATH_MAX];
    snprintf(path, sizeof(path), NFC_DIR "/%s.nfc", full);
    add(&f, path);
    CHECK_INT(nfc_name_unique(&ops, NFC_DIR, full, out, sizeof(out)), 0);
    CHECK_INT(strlen(out), NFC_NAME_MAX);
    CHECK(strcmp(out, full) != 0);
    CHECK_INT(nfc_name_unique(&ops, NFC_DIR, "!!", out, sizeof(out)), -EINVAL);
}

static void test_rename(void)
{
    fs_t f = { 0 };
    nfc_names_ops_t ops = { fs_exists, fs_rename, &f };
    add(&f, NFC_DIR "/Card.nfc");
    add(&f, NFC_DIR "/Other.nfc");

    CHECK_INT(nfc_name_rename(&ops, NFC_DIR, "Card", "Other"), -EEXIST);
    CHECK_INT(f.renames, 0);
    CHECK_INT(nfc_name_rename(&ops, NFC_DIR, "Card", "???"), -EINVAL);
    CHECK_INT(nfc_name_rename(&ops, NFC_DIR, "Card", "New Name"), 0);
    CHECK(fs_exists(&f, NFC_DIR "/NewName.nfc"));
    CHECK(!fs_exists(&f, NFC_DIR "/Card.nfc"));
    CHECK_INT(nfc_name_rename(&ops, NFC_DIR, "NewName", "NewName"), 0);
    CHECK_INT(nfc_name_rename(&ops, NFC_DIR, "Gone", "Else"), -ENOENT);
}

static void test_listing(void)
{
    CHECK(nfc_file_is_name("CARD.NFC"));
    CHECK(nfc_file_is_name("card.nfc"));
    CHECK(nfc_file_is_name("Card.Nfc"));
    CHECK(!nfc_file_is_name("card.nfc.bak"));
    char path[NFC_PATH_MAX];
    CHECK_INT(nfc_name_path("/sd/nfc", "x", path, sizeof(path)), 0);
    CHECK_STR(path, "/sd/nfc/x.nfc");
    CHECK_INT(nfc_name_path("/sd/nfc", "x", path, 8), -ENAMETOOLONG);
}

int main(void)
{
    test_sanitize();
    test_default();
    test_unique();
    test_rename();
    test_listing();
    return t_report("test_nfc_names");
}
