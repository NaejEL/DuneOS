/* Host stand-in for the supervisor calls of `service`: each prints a marker on stdout so a
 * test sees whether the bin got as far as the kernel. The state is one fixed board:
 *   up       runs, policy always, relaunched 3 times; goes a while after its stop
 *   down     was stopped by name
 *   shell    is the caller's own shell; job was started from it
 * and any other name is unknown to the supervisor. */
#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "duneos/slot_info.h"

static int s_polls_left = -1;   /* list calls `up` still answers to once stopped */

static void mark(const char *what, const char *name)
{
    write(STDOUT_FILENO, "SUPERVISOR-CALL ", 16);
    write(STDOUT_FILENO, what, strlen(what));
    write(STDOUT_FILENO, " ", 1);
    write(STDOUT_FILENO, name, strlen(name));
    write(STDOUT_FILENO, "\n", 1);
}

static int is(const char *a, const char *b) { return strcmp(a, b) == 0; }

int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count)
{
    static const duneos_slot_info_t rows[] = {
        { "up", true, 1, 3 }, { "shell", true, 1, 0 }, { "job", true, 0, 0 }, { "down", false, 1, 0 },
    };
    int n = 0;
    int gone = s_polls_left == 0;
    if (s_polls_left > 0) s_polls_left--;
    for (int i = gone; i < 4 && n < count; i++) out[n++] = rows[i];
    return n;
}

int duneos_supervisor_stop_by_name(const char *name)
{
    mark("stop", name);
    if (is(name, "shell")) return -EBUSY;
    if (!is(name, "up")) return -ENOENT;
    s_polls_left = 2;
    return 0;
}

int duneos_supervisor_start_by_name(const char *name)
{
    mark("start", name);
    return is(name, "down") ? 0 : is(name, "up") ? -EALREADY : -ENOENT;
}

int duneos_supervisor_restart_by_name(const char *name)
{
    mark("restart", name);
    return is(name, "up") ? 0 : is(name, "job") ? -EBUSY : -ENOENT;
}

int duneos_supervisor_launch(const char *path)
{
    mark("launch", path);
    return strstr(path, "nomem") ? -ENOMEM : 0;
}
