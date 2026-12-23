/* Host stand-in for the supervisor calls of stop/start/restart: each prints a
 * marker on stdout so a test sees whether the bin got as far as the kernel. */
#include <errno.h>
#include <string.h>
#include <unistd.h>

/* The supervisor knows every name but "nosuchapp", which it refuses with -ENOENT. */
static int called(const char *what, const char *name)
{
    write(STDOUT_FILENO, "SUPERVISOR-CALL ", 16);
    write(STDOUT_FILENO, what, strlen(what));
    write(STDOUT_FILENO, "\n", 1);
    return strcmp(name, "nosuchapp") == 0 ? -ENOENT : 0;
}

/* services: an empty slot table. */
int duneos_supervisor_list_slots(void *out, int count) { (void)out; (void)count; return 0; }

int duneos_supervisor_stop_by_name(const char *name)    { return called("stop", name); }
int duneos_supervisor_start_by_name(const char *name)   { return called("start", name); }
int duneos_supervisor_restart_by_name(const char *name) { return called("restart", name); }
