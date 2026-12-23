/*
 * The one-time move off known.yaml into wpa_supplicant.conf, from the SHIPPED
 * apps/system/wpa_supplicant/wpa_migrate.c, over real files in a scratch directory.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/known_yaml.h"
#include "wpa_migrate.h"
#include "tassert.h"

int duneos_data_path(const char *app, const char *file, char *out, size_t outsz)
{
    (void)app; (void)file;
    if (outsz) out[0] = '\0';
    return -ENODEV;
}

int duneos_data_path_lookup(const char *app, const char *file, char *out, size_t outsz)
{
    return duneos_data_path(app, file, out, outsz);
}

#define SECRET "fake-secret-AC7"

static char s_dir[64];
static char s_log[1024];

static void log_line(void *ctx, const char *line)
{
    (void)ctx;
    strncat(s_log, line, sizeof s_log - strlen(s_log) - 2);
    strcat(s_log, "\n");
}

static void put(const char *name, const char *text)
{
    char path[128];
    snprintf(path, sizeof path, "%s/%s", s_dir, name);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void path_of(const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", s_dir, name);
}

static int exists(const char *name)
{
    char path[128];
    path_of(name, path, sizeof path);
    return access(path, F_OK) == 0;
}

static void scratch(void)
{
    snprintf(s_dir, sizeof s_dir, "/tmp/wpa_migrate_XXXXXX");
    if (!mkdtemp(s_dir)) s_dir[0] = '\0';
    s_log[0] = '\0';
}

static void cleanup(void)
{
    const char *names[] = { "wpa.conf", "wpa.conf.tmp", "known.yaml", "seed.yaml", "legacy.yaml", "etc.conf" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char p[128];
        path_of(names[i], p, sizeof p);
        unlink(p);
    }
    rmdir(s_dir);
}

static const char KNOWN3[] =
    "networks:\n"
    "  - ssid: Home\n"
    "    psk: " SECRET "\n"
    "  - ssid: Office\n"
    "    psk: office-pass-1\n"
    "  - ssid: Cafe\n"
    "    psk: \n";

/* wpa_boot_load with stdout and stderr captured: neither may carry a key. */
static int load_quiet(const wpa_boot_paths_t *paths, wpa_conf_t *c, wpa_conf_err_t *err,
                      wpa_src_t *src, int *written)
{
    fflush(stdout);
    fflush(stderr);
    FILE *cap = tmpfile();
    CHECK(cap != NULL);
    int save1 = dup(1), save2 = dup(2);
    dup2(fileno(cap), 1);
    dup2(fileno(cap), 2);

    int rc = wpa_boot_load(paths, c, err, src, written, log_line, NULL);

    fflush(stdout);
    fflush(stderr);
    dup2(save1, 1);
    dup2(save2, 2);
    close(save1);
    close(save2);
    char out[512];
    rewind(cap);
    size_t n = fread(out, 1, sizeof out - 1, cap);
    out[n] = '\0';
    fclose(cap);
    CHECK(strstr(out, SECRET) == NULL);
    return rc;
}

static void test_three_known_plus_legacy_become_four_networks(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    put("legacy.yaml", "ssid: Old\npassword: legacy-pass-1\n");

    char data[128], known[128], legacy[128];
    path_of("wpa.conf", data, sizeof data);
    path_of("known.yaml", known, sizeof known);
    path_of("legacy.yaml", legacy, sizeof legacy);
    wpa_boot_paths_t p = { data, NULL, known, NULL, legacy };
    wpa_conf_t c;
    wpa_conf_err_t err;
    wpa_src_t src;
    int written;

    CHECK_INT(load_quiet(&p, &c, &err, &src, &written), 0);
    CHECK_INT(src, WPA_SRC_MIGRATED);
    CHECK_INT(written, 1);
    CHECK_INT(wpa_conf_count(&c), 4);
    CHECK(strstr(s_log, "migrated 4 networks from known.yaml") != NULL);
    CHECK(strstr(s_log, SECRET) == NULL);
    CHECK(exists("known.yaml"));
    CHECK(exists("legacy.yaml"));

    wpa_conf_t again;
    CHECK_INT(load_quiet(&p, &again, &err, &src, &written), 0);
    CHECK_INT(src, WPA_SRC_CONF);
    CHECK_INT(written, 0);
    CHECK_INT(wpa_conf_count(&again), 4);
    CHECK_STR(again.net[0].psk, SECRET);
    cleanup();
}

static void test_a_write_failure_keeps_the_networks_in_memory(void)
{
    scratch();
    put("known.yaml", KNOWN3);

    char known[128];
    path_of("known.yaml", known, sizeof known);
    wpa_boot_paths_t p = { "/nonexistent-dir/wpa.conf", NULL, known, NULL, NULL };
    wpa_conf_t c;
    wpa_conf_err_t err;
    wpa_src_t src;
    int written = 1;

    CHECK_INT(load_quiet(&p, &c, &err, &src, &written), 0);
    CHECK_INT(src, WPA_SRC_MIGRATED);
    CHECK_INT(written, 0);
    CHECK_INT(wpa_conf_count(&c), 3);
    CHECK(strstr(s_log, SECRET) == NULL);
    CHECK(exists("known.yaml"));
    cleanup();
}

static void test_the_etc_copy_is_read_when_there_is_nothing_to_migrate(void)
{
    scratch();
    put("etc.conf", "network={\n\tssid=\"Board\"\n\tpsk=\"board-pass-1\"\n}\n");

    char data[128], etc[128];
    path_of("wpa.conf", data, sizeof data);
    path_of("etc.conf", etc, sizeof etc);
    wpa_boot_paths_t p = { data, etc, NULL, NULL, NULL };
    wpa_conf_t c;
    wpa_conf_err_t err;
    wpa_src_t src;
    int written;

    CHECK_INT(load_quiet(&p, &c, &err, &src, &written), 0);
    CHECK_INT(src, WPA_SRC_ETC);
    CHECK_INT(wpa_conf_count(&c), 1);
    CHECK_STR(s_log, "");
    cleanup();
}

static void test_no_file_anywhere_is_an_empty_list(void)
{
    scratch();
    char data[128];
    path_of("wpa.conf", data, sizeof data);
    wpa_boot_paths_t p = { data, NULL, NULL, NULL, NULL };
    wpa_conf_t c;
    wpa_conf_err_t err;
    wpa_src_t src;
    int written;
    CHECK_INT(load_quiet(&p, &c, &err, &src, &written), 0);
    CHECK_INT(src, WPA_SRC_NONE);
    CHECK_INT(wpa_conf_count(&c), 0);
    cleanup();
}

static void test_a_bad_data_file_is_an_error_and_never_echoes_a_value(void)
{
    scratch();
    put("wpa.conf", "network={\n\tssid=\"A\"\n\tpsk=\"" SECRET "\"\n\teap=PEAP\n}\n");
    char data[128];
    path_of("wpa.conf", data, sizeof data);
    wpa_boot_paths_t p = { data, NULL, NULL, NULL, NULL };
    wpa_conf_t c;
    wpa_conf_err_t err;
    wpa_src_t src;
    int written;
    char msg[96];
    CHECK_INT(load_quiet(&p, &c, &err, &src, &written), -EINVAL);
    wpa_conf_errmsg(&err, msg, sizeof msg);
    CHECK(strstr(msg, "eap") != NULL);
    CHECK(strstr(msg, SECRET) == NULL);
    CHECK(strstr(s_log, SECRET) == NULL);
    cleanup();
}

int main(void)
{
    test_three_known_plus_legacy_become_four_networks();
    test_a_write_failure_keeps_the_networks_in_memory();
    test_the_etc_copy_is_read_when_there_is_nothing_to_migrate();
    test_no_file_anywhere_is_an_empty_list();
    test_a_bad_data_file_is_an_error_and_never_echoes_a_value();
    return t_report("test_wpa_migrate");
}
