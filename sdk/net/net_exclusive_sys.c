#include "duneos/net_exclusive.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/libdune.h>

extern int usleep(unsigned int usec);

extern int duneos_supervisor_stop_by_name(const char *name);

typedef struct {
    netx_say_fn say;
    void       *user;
} sys_ctx_t;

static sys_ctx_t s_sys;

static bool sys_running(const char *name, void *ctx)
{
    (void)ctx;
    /* A slot list that cannot be read (no memory) counts as running: never start a second daemon on a guess. */
    return duneos_app_slot(name, NULL) != -ENOENT;
}

static int sys_stop(const char *name, void *ctx)
{
    (void)ctx;
    return duneos_supervisor_stop_by_name(name);
}

static int sys_launch(const char *name, void *ctx)
{
    (void)ctx;
    static const char *const dirs[] = { "/bin", "/sd/bin", "/sd/apps" };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char path[64];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s.dap", dirs[i], name);
        if (stat(path, &st) == 0) return duneos_supervisor_launch(path) >= 0 ? 0 : -1;
    }
    return -1;
}

static bool sys_has_psram(void *ctx)
{
    (void)ctx;
    char info[160];
    int fd = open("/board.info", O_RDONLY);
    if (fd < 0) return false;
    int n = (int)read(fd, info, sizeof(info) - 1);
    close(fd);
    if (n <= 0) return false;
    info[n] = '\0';
    return netx_info_has_psram(info);
}

static void sys_say(const char *msg, void *ctx)
{
    (void)ctx;
    if (s_sys.say) s_sys.say(msg, s_sys.user);
}

static void sys_wait_ms(unsigned ms, void *ctx)
{
    (void)ctx;
    usleep(ms * 1000u);
}

void netx_sys_ops(netx_ops_t *ops, netx_say_fn say, void *ctx)
{
    s_sys.say  = say;
    s_sys.user = ctx;
    ops->running   = sys_running;
    ops->stop      = sys_stop;
    ops->launch    = sys_launch;
    ops->has_psram = sys_has_psram;
    ops->say       = sys_say;
    ops->wait_ms   = sys_wait_ms;
    ops->ctx       = NULL;
}
