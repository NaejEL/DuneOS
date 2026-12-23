/*
 * kb_iomatrix's configuration loader, from the SHIPPED apps/system/kb_iomatrix/kb_config.c,
 * over real files in a scratch directory: the /data copy wins over /etc, a key outside the
 * four modifiers is refused by name.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "kb_config.h"
#include "tassert.h"

static char s_dir[64];
static char s_data[96], s_etc[96];

static void write_file(const char *path, const char *text)
{
    if (!text) {
        unlink(path);
        return;
    }
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void files(const char *data_text, const char *etc_text)
{
    write_file(s_data, data_text);
    write_file(s_etc, etc_text);
}

static const char SEED[] =
    "# kb_iomatrix\n"
    "fn:    toggle     # arrows sticky\n"
    "shift: toggle\n"
    "ctrl:  oneshot\n"
    "alt:   oneshot\n";

static void test_the_data_copy_wins_over_etc(void)
{
    files("fn: momentary\n", SEED);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_DATA);
    CHECK_INT(c.modes[0], KB_MOMENTARY);
    CHECK_INT(c.modes[1], KB_TOGGLE);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK_INT(c.modes[3], KB_ONESHOT);
    CHECK_STR(c.refused, "");
}

static void test_etc_is_read_when_there_is_no_data_copy(void)
{
    files(NULL, SEED);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK_INT(c.modes[0], KB_TOGGLE);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK_INT(c.modes[3], KB_ONESHOT);
}

static void test_no_file_keeps_the_defaults(void)
{
    files(NULL, NULL);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_DEFAULT);
    for (int i = 0; i < KB_MODS; i++) CHECK_INT(c.modes[i], KB_TOGGLE);
    kb_config_load(NULL, NULL, &c);
    CHECK_INT(c.src, KB_SRC_DEFAULT);
}

static void test_a_key_outside_the_four_is_refused_by_name_and_etc_is_used(void)
{
    files("fn: momentary\nopt: toggle\n", SEED);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK(strstr(c.refused, "opt") != NULL);
    CHECK(strstr(c.refused, "line 2") != NULL);
    CHECK_INT(c.modes[0], KB_TOGGLE);
}

static void test_parse_names_the_key_and_line(void)
{
    char text[] = "fn: toggle\n\nmeta: oneshot\n";
    kb_mode_t m[KB_MODS] = { KB_MOMENTARY, KB_TOGGLE, KB_TOGGLE, KB_TOGGLE };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), -EINVAL);
    CHECK(strstr(err, "meta") != NULL);
    CHECK(strstr(err, "line 3") != NULL);
    CHECK_INT(m[0], KB_MOMENTARY);

    char noval[] = "fn\n";
    CHECK_INT(kb_config_parse(noval, m, err, sizeof err), -EINVAL);
}

static void test_modes_and_comments(void)
{
    char text[] = "# header\nfn: momentary  # hold\nshift:one-shot\r\nctrl: toggle\nalt: toggle";
    kb_mode_t m[KB_MODS] = { KB_ONESHOT, KB_ONESHOT, KB_ONESHOT, KB_ONESHOT };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), 0);
    CHECK_INT(m[0], KB_MOMENTARY);
    CHECK_INT(m[1], KB_ONESHOT);
    CHECK_INT(m[2], KB_TOGGLE);
    CHECK_INT(m[3], KB_TOGGLE);
}

static void test_an_unknown_mode_is_refused_by_name_and_changes_nothing(void)
{
    char text[] = "fn: momentary\nshift: banana\n";
    kb_mode_t m[KB_MODS] = { KB_TOGGLE, KB_TOGGLE, KB_TOGGLE, KB_TOGGLE };
    char err[96];
    CHECK_INT(kb_config_parse(text, m, err, sizeof err), -EINVAL);
    CHECK(strstr(err, "shift") != NULL);
    CHECK(strstr(err, "line 2") != NULL);
    CHECK(strstr(err, "banana") == NULL);
    CHECK_INT(m[0], KB_TOGGLE);

    files("fn: banana\n", SEED);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_ETC);
    CHECK_INT(c.modes[2], KB_ONESHOT);
    CHECK(strstr(c.refused, "fn") != NULL);
}

static void test_a_file_over_the_buffer_is_reported_not_cut(void)
{
    char big[1500];
    memset(big, ' ', sizeof big);
    memcpy(big, "fn: momentary\n", 14);
    big[sizeof big - 2] = '\n';
    big[sizeof big - 1] = '\0';
    files(big, NULL);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_DEFAULT);
    CHECK(strstr(c.refused, "longer than 1023") != NULL);
    CHECK_INT(c.modes[0], KB_TOGGLE);
}

static void test_a_long_file_under_the_buffer_is_read_whole(void)
{
    char text[1000];
    size_t n = 0;
    for (int i = 0; i < 60; i++) n += (size_t)snprintf(text + n, sizeof text - n, "# padding %02d\n", i);
    snprintf(text + n, sizeof text - n, "alt: momentary\n");
    files(text, NULL);
    kb_config_t c;
    kb_config_load(s_data, s_etc, &c);
    CHECK_INT(c.src, KB_SRC_DATA);
    CHECK_INT(c.modes[3], KB_MOMENTARY);
}

int main(void)
{
    snprintf(s_dir, sizeof s_dir, "/tmp/kbconf_XXXXXX");
    if (!mkdtemp(s_dir)) return 1;
    snprintf(s_data, sizeof s_data, "%s/data.yaml", s_dir);
    snprintf(s_etc, sizeof s_etc, "%s/etc.yaml", s_dir);

    test_an_unknown_mode_is_refused_by_name_and_changes_nothing();
    test_the_data_copy_wins_over_etc();
    test_etc_is_read_when_there_is_no_data_copy();
    test_no_file_keeps_the_defaults();
    test_a_file_over_the_buffer_is_reported_not_cut();
    test_a_long_file_under_the_buffer_is_read_whole();
    test_a_key_outside_the_four_is_refused_by_name_and_etc_is_used();
    test_parse_names_the_key_and_line();
    test_modes_and_comments();

    unlink(s_data);
    unlink(s_etc);
    rmdir(s_dir);
    return t_report("test_kb_config");
}
