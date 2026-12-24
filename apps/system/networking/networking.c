/*
 * networking — applies /etc/network/interfaces (overridden by /data/network/interfaces)
 * as interfaces appear: Debian's networking.service and udev's allow-hotplug in one
 * service, because DuneOS has no udev and init.yaml cannot pass `-a`.
 *
 * It applies every auto and allow-hotplug interface once, as soon as the interface is
 * registered, and exits when every listed interface has been applied. Verb RELOAD (via
 * duneos_send) re-reads the file and applies the stanzas that changed. With no file it
 * exits at once.
 */

#include <errno.h>
#include <string.h>
#include <time.h>

#include <duneos/bin_args.h>
#include "duneos/ifupdown_sys.h"
#include "duneos/libdune.h"

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Out of app_main's frame: the buffer is needed once, the service loop runs on. */
__attribute__((noinline)) static void refuse_arguments(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[2];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 2);
    if (argc < 2) return;
    if (argv[1][0] == '-' && argv[1][1]) duneos_bin_badopt("networking", argv[1][1], "usage: networking");
    else duneos_bin_err("networking", "usage: networking");
    duneos_exit(1);
}

void app_main(void)
{
    refuse_arguments();

    ifu_sys_t sys;
    ifu_io_t io;
    ifu_ops_t ops;
    if (ifu_sys_open(&sys, "networking", &io, &ops) != 0) duneos_exit(1);

    static ifu_net_t net;
    ifu_config_t cfg;
    int refused = 0;
    int rc = ifu_load(NULL, &cfg, &io, &refused);
    if (rc != 0) {
        ifu_sys_close(&sys);
        duneos_exit(rc == -ENOENT ? 0 : 1);
    }
    ifu_net_init(&net, &cfg);

    const ifu_opts_t opts = { .prog = "networking" };
    int left = ifu_net_poll(&net, now_ms(), &ops, &opts);
    duneos_service_ready();

    while (left > 0) {
        duneos_msg_t msg;
        int n = duneos_recv(&msg, IFU_NET_POLL_MS);
        if (n > 0) {
            msg.data[sizeof(msg.data) - 1] = '\0';
            if (strcmp(msg.data, "RELOAD") == 0 && ifu_load(NULL, &cfg, &io, &refused) == 0)
                ifu_net_reload(&net, &cfg);
        }
        left = ifu_net_poll(&net, now_ms(), &ops, &opts);
    }

    ifu_sys_close(&sys);
}
