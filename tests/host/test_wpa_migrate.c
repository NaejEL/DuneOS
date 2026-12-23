/*
 * The one-time move off known.yaml into wpa_supplicant.conf, from the SHIPPED
 * apps/system/wpa_migrate/wpa_migrate.c, over real files in a scratch directory.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

static void path_of(const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", s_dir, name);
}

static void put(const char *name, const char *text)
{
    char path[128];
    path_of(name, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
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
    const char *names[] = { "wpa.conf", "wpa.conf.tmp", "known.yaml", "seed.yaml", "legacy.yaml", "seed.conf", "alt.conf", "snap.raw" };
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

static wpa_mig_paths_t paths(char *conf, char *known, char *seed, char *legacy)
{
    path_of("wpa.conf", conf, 128);
    path_of("known.yaml", known, 128);
    path_of("seed.yaml", seed, 128);
    path_of("legacy.yaml", legacy, 128);
    wpa_mig_paths_t p = { conf, known, seed, legacy, NULL, NULL };
    return p;
}

/* wpa_migrate with stdout and stderr captured: neither may carry a key. */
static int run_quiet(const wpa_mig_paths_t *p, wpa_save_fn save)
{
    fflush(stdout);
    fflush(stderr);
    FILE *cap = tmpfile();
    CHECK(cap != NULL);
    int save1 = dup(1), save2 = dup(2);
    dup2(fileno(cap), 1);
    dup2(fileno(cap), 2);

    int rc = wpa_migrate(p, save, log_line, NULL);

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
    CHECK(strstr(s_log, SECRET) == NULL);
    return rc;
}

static void test_three_known_plus_legacy_become_four_networks(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    put("legacy.yaml", "ssid: Old\npassword: legacy-pass-1\n");
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, wpa_conf_save), 4);
    CHECK(strstr(s_log, "migrated 4 networks from known.yaml") != NULL);
    CHECK(exists("known.yaml"));
    CHECK(exists("legacy.yaml"));

    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(c, &conf, &err), 0);
    CHECK_INT(wpa_conf_count(&conf), 4);
    CHECK_STR(conf.net[0].psk, SECRET);

    s_log[0] = '\0';
    CHECK_INT(run_quiet(&p, wpa_conf_save), 0);
    CHECK_STR(s_log, "");
    cleanup();
}

static void test_the_legacy_file_takes_its_keys_in_either_order(void)
{
    scratch();
    put("legacy.yaml", "password: " SECRET "\nssid: Old\n");
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, wpa_conf_save), 1);
    CHECK(strstr(s_log, "from config.yaml") != NULL);
    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(c, &conf, &err), 0);
    CHECK_STR(conf.net[0].ssid, "Old");
    CHECK_STR(conf.net[0].psk, SECRET);
    cleanup();
}

static void test_quotes_and_crlf_are_taken(void)
{
    scratch();
    put("known.yaml",
        "networks:\r\n"
        "  - ssid: \"Home Net\"\r\n"
        "    psk: \"" SECRET "\"\r\n"
        "  - ssid: Office\r\n"
        "    psk: office-pass-1\r\n");
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, wpa_conf_save), 2);
    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(c, &conf, &err), 0);
    CHECK_STR(conf.net[0].ssid, "Home Net");
    CHECK_STR(conf.net[0].psk, SECRET);
    CHECK_STR(conf.net[1].ssid, "Office");
    CHECK_STR(conf.net[1].psk, "office-pass-1");
    cleanup();
}

static void test_the_seed_is_read_when_there_is_no_data_copy(void)
{
    scratch();
    put("seed.yaml", KNOWN3);
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, wpa_conf_save), 3);
    cleanup();
}

static int full_flash(const char *path, const wpa_conf_t *conf)
{
    (void)conf;
    FILE *f = fopen(path, "w");
    if (f) {
        fputs("network={\n\tssid=\"Ho", f);
        fclose(f);
    }
    return -ENOSPC;
}

static void test_a_full_flash_leaves_the_old_files_and_no_new_one(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, full_flash), -ENOSPC);
    CHECK(!exists("wpa.conf"));
    CHECK(exists("known.yaml"));
    CHECK(strstr(s_log, "old files are untouched") != NULL);

    s_log[0] = '\0';
    CHECK_INT(run_quiet(&p, wpa_conf_save), 3);
    cleanup();
}

static int truncating_save(const char *path, const wpa_conf_t *conf)
{
    (void)conf;
    FILE *f = fopen(path, "w");
    if (f) {
        fputs("network={\n\tssid=\"Home\"\n\tkey_mgmt=NONE\n}\n", f);
        fclose(f);
    }
    return 0;
}

static void test_a_short_write_is_caught_by_the_read_back(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK(run_quiet(&p, truncating_save) < 0);
    CHECK(!exists("wpa.conf"));
    CHECK(exists("known.yaml"));
    cleanup();
}

static void test_an_existing_conf_is_never_touched(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    put("wpa.conf", "network={\n\tssid=\"Board\"\n\tkey_mgmt=NONE\n}\n");
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);

    CHECK_INT(run_quiet(&p, wpa_conf_save), 0);
    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(c, &conf, &err), 0);
    CHECK_INT(wpa_conf_count(&conf), 1);
    cleanup();
}

static void test_no_old_file_is_nothing_to_do(void)
{
    scratch();
    char c[128], k[128], s[128], l[128];
    wpa_mig_paths_t p = paths(c, k, s, l);
    CHECK_INT(run_quiet(&p, wpa_conf_save), 0);
    CHECK(!exists("wpa.conf"));
    cleanup();
}

static char s_refuse[128];

static int refuse_one_path(const char *path, const wpa_conf_t *conf)
{
    if (strcmp(path, s_refuse) == 0) return -ENOSPC;
    return wpa_conf_save(path, conf);
}

static void test_a_full_flash_keeps_the_networks_in_the_temporary_copy(void)
{
    scratch();
    put("known.yaml", KNOWN3);
    char c[128], k[128], s[128], l[128], a[128];
    wpa_mig_paths_t p = paths(c, k, s, l);
    path_of("alt.conf", a, sizeof a);
    p.alt = a;
    snprintf(s_refuse, sizeof s_refuse, "%s", c);

    CHECK_INT(run_quiet(&p, refuse_one_path), 3);
    CHECK(!exists("wpa.conf"));
    CHECK(exists("known.yaml"));
    CHECK(strstr(s_log, "temporary copy") != NULL);
    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(a, &conf, &err), 0);
    CHECK_INT(wpa_conf_count(&conf), 3);
    CHECK_STR(conf.net[0].psk, SECRET);

    CHECK(run_quiet(&p, full_flash) < 0);
    CHECK(!exists("alt.conf"));
    cleanup();
}

static void test_every_network_skipped_still_writes_a_conf_so_it_runs_once(void)
{
    scratch();
    put("known.yaml", "networks:\n  - ssid: Home\n    psk: short\n");
    put("seed.conf", "network={\n\tssid=\"Board\"\n\tkey_mgmt=NONE\n}\n");
    char c[128], k[128], s[128], l[128], e[128];
    wpa_mig_paths_t p = paths(c, k, s, l);
    path_of("seed.conf", e, sizeof e);
    p.seed_conf = e;

    CHECK_INT(run_quiet(&p, wpa_conf_save), 1);
    CHECK(strstr(s_log, "skipped 1 networks") != NULL);
    CHECK(strstr(s_log, "migrated") == NULL);
    CHECK(exists("wpa.conf"));
    wpa_conf_t conf;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(c, &conf, &err), 0);
    CHECK_INT(wpa_conf_count(&conf), 1);
    CHECK_STR(conf.net[0].ssid, "Board");

    s_log[0] = '\0';
    CHECK_INT(run_quiet(&p, wpa_conf_save), 0);
    CHECK_STR(s_log, "");
    cleanup();
}

static void dump_conf(const char *name, const wpa_conf_t *c, size_t len)
{
    char path[128];
    path_of(name, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(c, 1, len, f);
    fclose(f);
}

static void test_save_config_writes_the_list_the_daemon_left_raw(void)
{
    scratch();
    wpa_conf_t c;
    wpa_conf_init(&c);
    c.update_config = 1;
    int a = wpa_conf_add(&c), t = wpa_conf_add(&c);
    CHECK(wpa_net_set(&c.net[a], "ssid", "\"Home\"") == 0);
    CHECK(wpa_net_set(&c.net[a], "psk", "\"" SECRET "\"") == 0);
    CHECK(wpa_net_set(&c.net[t], "ssid", "\"Cafe\"") == 0);
    c.net[t].key_mgmt = WPA_KM_NONE;
    c.net[t].temp = 1;
    dump_conf("snap.raw", &c, sizeof c);

    char snap[128], conf[128];
    path_of("snap.raw", snap, sizeof snap);
    path_of("wpa.conf", conf, sizeof conf);
    CHECK_INT(wpa_save_snapshot(snap, conf, wpa_conf_save), 0);

    wpa_conf_t back;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_load(conf, &back, &err), 0);
    CHECK_INT(wpa_conf_count(&back), 1);
    CHECK_STR(back.net[0].ssid, "Home");
    CHECK(back.update_config == 1);
    cleanup();
}

static void test_save_config_refuses_a_snapshot_of_the_wrong_size(void)
{
    scratch();
    wpa_conf_t c;
    wpa_conf_init(&c);
    dump_conf("snap.raw", &c, sizeof c - 1);
    char snap[128], conf[128];
    path_of("snap.raw", snap, sizeof snap);
    path_of("wpa.conf", conf, sizeof conf);
    CHECK_INT(wpa_save_snapshot(snap, conf, wpa_conf_save), -EIO);
    CHECK(!exists("wpa.conf"));
    char missing[128];
    path_of("none.raw", missing, sizeof missing);
    CHECK_INT(wpa_save_snapshot(missing, conf, wpa_conf_save), -EIO);
    cleanup();
}

int main(void)
{
    test_three_known_plus_legacy_become_four_networks();
    test_the_legacy_file_takes_its_keys_in_either_order();
    test_quotes_and_crlf_are_taken();
    test_the_seed_is_read_when_there_is_no_data_copy();
    test_a_full_flash_leaves_the_old_files_and_no_new_one();
    test_a_short_write_is_caught_by_the_read_back();
    test_an_existing_conf_is_never_touched();
    test_no_old_file_is_nothing_to_do();
    test_a_full_flash_keeps_the_networks_in_the_temporary_copy();
    test_every_network_skipped_still_writes_a_conf_so_it_runs_once();
    test_save_config_writes_the_list_the_daemon_left_raw();
    test_save_config_refuses_a_snapshot_of_the_wrong_size();
    return t_report("test_wpa_migrate");
}
