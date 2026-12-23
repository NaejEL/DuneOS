/*
 * kb_iomatrix's configuration loader, from the SHIPPED apps/system/kb_iomatrix/kb_config.c:
 * the /data copy wins over /etc, a key outside the four modifiers is refused by name.
 */

#include <errno.h>
#include <string.h>

#include "kb_config.h"
#include "tassert.h"

typedef struct {
    const char *data_text;   /* NULL: no such file */
    const char *etc_text;
} fake_fs_t;

static int rd(void *ctx, const char *path, char *buf, size_t cap)
{
    const fake_fs_t *fs = ctx;
    const char *t = strcmp(path, "/data/kb_iomatrix/config.yaml") == 0 ? fs->data_text
                  : strcmp(path, "/etc/kb_iomatrix/config.yaml") == 0 ? fs->etc_text : NULL;
    if (!t) return -ENOENT;
    size_t n = strlen(t);
    if (n >= cap) n = cap - 1;
    memcpy(buf, t, n);
    buf[n] = '\0';
    return (int)n;
}

#define DATA "/data/kb_iomatrix/config.yaml"
#define ETC  "/etc/kb_iomatrix/config.yaml"

static const char SEED[] =
    "# kb_iomatrix\n"
    "fn:    toggle     # arrows sticky\n"
    "shift: toggle\n"
    "ctrl:  oneshot\n"
    "alt:   oneshot\n";

static void test_the_data_copy_wins_over_etc(void)
{
    fake_fs_t fs = { "fn: momentary\n", SEED };
    kb_config_t c;
    kb_config_load(DATA, ETC, rd, &fs, &c);
    CHECK_INT(c.src, KB_SRC_DATA);
    CHECK_INT(c.modes[0], KB_MOMENTARY);
    CHECK_INT(c.modes[1], KB_TOGGLE);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK_INT(c.modes[3], KB_ONESHOT);
    CHECK_STR(c.refused, "");
}

static void test_etc_is_read_when_there_is_no_data_copy(void)
{
    fake_fs_t fs = { NULL, SEED };
    kb_config_t c;
    kb_config_load(DATA, ETC, rd, &fs, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK_INT(c.modes[0], KB_TOGGLE);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK_INT(c.modes[3], KB_ONESHOT);
}

static void test_no_file_keeps_the_defaults(void)
{
    fake_fs_t fs = { NULL, NULL };
    kb_config_t c;
    kb_config_load(DATA, ETC, rd, &fs, &c);
    CHECK_INT(c.src, KB_SRC_DEFAULT);
    for (int i = 0; i < KB_MODS; i++) CHECK_INT(c.modes[i], KB_TOGGLE);
}

static void test_a_key_outside_the_four_is_refused_by_name_and_etc_is_used(void)
{
    fake_fs_t fs = { "fn: momentary\nopt: toggle\n", SEED };
    kb_config_t c;
    kb_config_load(DATA, ETC, rd, &fs, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK(strstr(c.refused, "opt") != NULL);
    CHECK(strstr(c.refused, "line 2") != NULL);
    CHECK_INT(c.modes[0], KB_TOGGLE);
}

static void test_parse_names_the_key_and_line(void)
{
    char text[] = "fn: toggle\n\nmeta: oneshot\n";
    kb_mode_t m[KB_MODS] = { KB_TOGGLE, KB_TOGGLE, KB_TOGGLE, KB_TOGGLE };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), -EINVAL);
    CHECK(strstr(err, "meta") != NULL);
    CHECK(strstr(err, "line 3") != NULL);

    char noval[] = "fn\n";
    CHECK_INT(kb_config_parse(noval, m, err, sizeof err), -EINVAL);
}

static void test_modes_and_comments(void)
{
    char text[] = "# header\nfn: momentary  # hold\nshift:one-shot\nctrl: toggle\nalt: toggle\n";
    kb_mode_t m[KB_MODS] = { KB_ONESHOT, KB_ONESHOT, KB_ONESHOT, KB_ONESHOT };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), 0);
    CHECK_INT(m[0], KB_MOMENTARY);
    CHECK_INT(m[1], KB_ONESHOT);
    CHECK_INT(m[2], KB_TOGGLE);
    CHECK_INT(m[3], KB_TOGGLE);
    CHECK_STR(kb_mod_name(1), "shift");
}

static void test_an_unknown_mode_is_refused_by_name(void)
{
    char text[] = "fn: banana\n";
    kb_mode_t m[KB_MODS] = { KB_TOGGLE, KB_TOGGLE, KB_TOGGLE, KB_TOGGLE };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), -EINVAL);
    CHECK(strstr(err, "fn") != NULL);
    CHECK(strstr(err, "line 1") != NULL);

    fake_fs_t fs = { "fn: banana\n", SEED };
    kb_config_t c;
    kb_config_load(DATA, ETC, rd, &fs, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK(strstr(c.refused, "mode") != NULL);
}

int main(void)
{
    test_an_unknown_mode_is_refused_by_name();
    test_the_data_copy_wins_over_etc();
    test_etc_is_read_when_there_is_no_data_copy();
    test_no_file_keeps_the_defaults();
    test_a_key_outside_the_four_is_refused_by_name_and_etc_is_used();
    test_parse_names_the_key_and_line();
    test_modes_and_comments();
    return t_report("test_kb_config");
}
