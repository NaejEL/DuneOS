#include "logread_cli.h"

#include <string.h>
#include <strings.h>

int logread_parse(int argc, char **argv, int *follow)
{
    *follow = 0;
    int i = 1;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        for (const char *f = s + 1; *f; f++) {
            if (*f == 'f') *follow = 1;
            else return *f;
        }
    }
    return i < argc ? '-' : 0;
}

/* An app's log (name.log), a syslogd file (messages, kern) or a rotated one (messages.0). */
static int is_log_name(const char *name, size_t len)
{
    if (len >= 5 && strcasecmp(name + len - 4, ".log") == 0) return 1;
    const char *dot = strchr(name, '.');
    if (!dot) return 1;
    for (const char *p = dot + 1; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    return dot[1] != '\0';
}

int logread_add(logread_files_t *f, const char *name)
{
    size_t len = strlen(name);
    if (len < 2 || len >= LOGREAD_NAME_MAX || name[0] == '.') return 0;
    if (!is_log_name(name, len)) return 0;
    if (f->count >= LOGREAD_MAX_FILES) return -1;
    size_t at = f->count;
    while (at > 0 && strcmp(f->name[at - 1], name) > 0) {
        memcpy(f->name[at], f->name[at - 1], LOGREAD_NAME_MAX);
        at--;
    }
    memcpy(f->name[at], name, len + 1);
    f->count++;
    return 1;
}

long logread_resume_offset(long off, long size)
{
    return size < off ? 0 : off;
}
