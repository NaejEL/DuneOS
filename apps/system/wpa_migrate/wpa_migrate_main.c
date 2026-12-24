/*
 * wpa_migrate [-c FILE] — the one-time move off known.yaml (wpa_migrate.h). wpa_supplicant
 * starts it when it has no data copy of its conf and an old file exists; it works and exits.
 * wpa_migrate -w FILE is the daemon's SAVE_CONFIG writer (wpa_save_snapshot).
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/libdune.h"

#include "wpa_migrate.h"

#define DATA_DIR "/data/wpa_supplicant"

static void print_line(void *ctx, const char *line)
{
    (void)ctx;
    char out[100];
    int n = snprintf(out, sizeof out, "%s\n", line);
    if (n > 0) write(STDOUT_FILENO, out, (size_t)n);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    int argc = duneos_bin_args_flags(ab, sizeof(ab), argv, 4);

    if (argc == 3 && strcmp(argv[1], "-w") == 0)
        duneos_exit(wpa_save_snapshot(WPA_SAVE_PATH, argv[2], wpa_conf_save) != 0);

    const char *conf = DATA_DIR "/wpa_supplicant.conf";
    if (argc == 3 && strcmp(argv[1], "-c") == 0) conf = argv[2];
    else if (argc > 1 || (mkdir(DATA_DIR, 0755) != 0 && errno != EEXIST)) duneos_exit(2);

    wpa_mig_paths_t p = { conf, "/data/wifi/known.yaml", "/etc/wifi/known.yaml",
                          "/etc/wifi_daemon/config.yaml", WPA_RUN_CONF,
                          "/etc/wpa_supplicant/wpa_supplicant.conf" };
    if (wpa_migrate(&p, wpa_conf_save, print_line, NULL) < 0) duneos_exit(1);
}
