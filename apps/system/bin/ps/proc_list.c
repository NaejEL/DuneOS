#include "proc_list.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int proc_parse_status(const char *text, proc_entry_t *out)
{
    int have_name = 0, have_pid = 0;
    out->state = 'S';
    for (const char *p = text; *p;) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (strncmp(p, "Name:\t", 6) == 0 && len > 6) {
            size_t n = len - 6 < PROC_NAME_MAX - 1 ? len - 6 : PROC_NAME_MAX - 1;
            memcpy(out->name, p + 6, n);
            out->name[n] = '\0';
            have_name = 1;
        } else if (strncmp(p, "Pid:\t", 5) == 0) {
            out->pid = atoi(p + 5);
            have_pid = 1;
        } else if (strncmp(p, "State:\t", 7) == 0 && len > 7) {
            out->state = p[7];
        }
        p = eol ? eol + 1 : p + len;
    }
    return have_name && have_pid ? 0 : -1;
}

int proc_list_each(proc_visit_fn fn, void *ctx)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[280], text[320];
        snprintf(path, sizeof path, "/proc/%s/status", e->d_name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        int got = (int)read(fd, text, sizeof(text) - 1);
        close(fd);
        if (got <= 0) continue;
        text[got] = '\0';
        proc_entry_t entry;
        if (proc_parse_status(text, &entry) == 0 && fn(&entry, ctx) != 0) break;
    }
    closedir(d);
    return 0;
}
