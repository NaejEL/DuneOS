#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdbool.h>

/* Listing buffer size — app slots are RAM-limited (grow-only pool) in the
 * kernel; this just bounds how many we show in one `services` call. */
#define DUNEOS_MAX_RUNNING_APPS  16
#define DUNEOS_APP_NAME_MAX      64
typedef enum {
    DUNEOS_RESTART_NO         = 0,
    DUNEOS_RESTART_ALWAYS     = 1,
    DUNEOS_RESTART_ON_FAILURE = 2,
} duneos_restart_policy_t;
typedef struct {
    char                    name[DUNEOS_APP_NAME_MAX];
    bool                    active;
    duneos_restart_policy_t restart_policy;
    unsigned int            restart_count;
} duneos_slot_info_t;
extern int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count);

#include <duneos/bin_args.h>

#define USAGE "usage: services"

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outn(const char *s) { out(s); out("\r\n"); }
static void outf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}

static const char *policy_str(duneos_restart_policy_t p)
{
    if (p == DUNEOS_RESTART_ALWAYS)     return "always";
    if (p == DUNEOS_RESTART_ON_FAILURE) return "on-failure";
    return "no";
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("services", o.bad, USAGE); duneos_exit(1); }
    if (o.argi < argc) { duneos_bin_err("services", USAGE); duneos_exit(1); }

    duneos_slot_info_t slots[DUNEOS_MAX_RUNNING_APPS];
    int n = duneos_supervisor_list_slots(slots, DUNEOS_MAX_RUNNING_APPS);
    if (n < 0) { duneos_bin_err("services", "cannot list the services"); duneos_exit(1); }
    outn("NAME                STATE   POLICY      RESTARTS");
    outn("--------------------------------------------------");
    int running = 0;
    for (int i = 0; i < n; i++) {
        outf("%-20s%-8s%-12s%u\r\n", slots[i].name,
             slots[i].active ? "active" : "stopped",
             policy_str(slots[i].restart_policy), slots[i].restart_count);
        if (slots[i].active) running++;
    }
    if (!running) outn("(no running services)");
}
