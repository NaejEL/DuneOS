/*
 * wpa_cli — the control client of wpa_supplicant, in wpa_cli's commands (see wpa_cli_cli.h).
 * Each command is one request to the daemon (<duneos/wpa_client.h>); its reply is printed as
 * it came.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/libdune.h"
#include "duneos/wpa_client.h"

#include "wpa_cli_cli.h"

static int bin_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[12];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 12);
    (void)cwd;
    if (argc <= 0) {
        argc = 1;
        argv[0] = (char *)"wpa_cli";
    }

    wpa_cmd_t c;
    wpa_parse(argc, argv, &c);
    if (c.kind == WPA_BAD_IFACE) {
        char m[48];
        snprintf(m, sizeof m, "%s: no such interface", c.word);
        duneos_bin_err("wpa_cli", m);
        return WPA_EXIT_FAIL;
    }
    if (c.kind == WPA_BAD_COMMAND) {
        char m[64];
        snprintf(m, sizeof m, "%s: unknown command", c.word);
        duneos_bin_err("wpa_cli", m);
        return WPA_EXIT_USAGE;
    }
    if (c.kind != WPA_OK) {
        duneos_bin_err("wpa_cli", WPA_USAGE);
        return WPA_EXIT_USAGE;
    }

    char reply[WPA_REPLY_MAX + 1];
    int rc = wpa_client_request(c.line, reply, sizeof reply, c.timeout_ms);
    if (rc == -ENOENT) {
        duneos_bin_err("wpa_cli", "wpa_supplicant not running (try: run -b wpa_supplicant)");
        return WPA_EXIT_FAIL;
    }
    if (rc != 0) {
        duneos_bin_err("wpa_cli", "no answer from wpa_supplicant");
        return WPA_EXIT_FAIL;
    }

    size_t n = strlen(reply);
    write(STDOUT_FILENO, reply, n);
    if (n == 0 || reply[n - 1] != '\n') write(STDOUT_FILENO, "\n", 1);
    return wpa_reply_failed(reply) ? WPA_EXIT_FAIL : WPA_EXIT_OK;
}

void app_main(void)
{
    int rc = bin_main();
    if (rc != 0) duneos_exit(rc);
}
