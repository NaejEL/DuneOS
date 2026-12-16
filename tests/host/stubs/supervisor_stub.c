/* Host stand-in for the supervisor calls of stop/start/restart: each prints a
 * marker on stdout so a test sees whether the bin got as far as the kernel. */
#include <string.h>
#include <unistd.h>

static int called(const char *what)
{
    write(STDOUT_FILENO, "SUPERVISOR-CALL ", 16);
    write(STDOUT_FILENO, what, strlen(what));
    write(STDOUT_FILENO, "\n", 1);
    return 0;
}

int duneos_supervisor_stop_by_name(const char *name)    { (void)name; return called("stop"); }
int duneos_supervisor_start_by_name(const char *name)   { (void)name; return called("start"); }
int duneos_supervisor_restart_by_name(const char *name) { (void)name; return called("restart"); }
