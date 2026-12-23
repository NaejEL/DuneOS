#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#include <duneos/battery_ioctl.h>
#include <duneos/bin_args.h>

#define USAGE "usage: battery"

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("battery", o.bad, USAGE); duneos_exit(1); }
    if (o.argi < argc) { duneos_bin_err("battery", USAGE); duneos_exit(1); }

    battery_info_t info;
    if (battery_sys_read(&info) < 0) {
        duneos_bin_err("battery", "no source available (" BATTERY_SYS_DIR " is missing)");
        duneos_exit(1);
    }

    const char *status_str =
        (info.status == BATTERY_CHARGING) ? "charging"    :
        (info.status == BATTERY_FULL)     ? "full"        : "discharging";

    outf("voltage: %u mV  charge: %u%%  status: %s\r\n",
         info.voltage_mv, (unsigned)info.percent, status_str);
}
