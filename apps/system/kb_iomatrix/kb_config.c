#include "kb_config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The index of `s` among the NUL-separated words of `tab`, or -1. */
static int word_index(const char *tab, const char *s)
{
    for (int i = 0; *tab; i++, tab += strlen(tab) + 1)
        if (strcmp(tab, s) == 0) return i;
    return -1;
}

int kb_config_parse(char *text, kb_mode_t modes[KB_MODS], char *err, size_t errcap)
{
    static const char MODES[] = "momentary\0toggle\0oneshot\0one-shot";
    static const kb_mode_t MODE_ID[] = { KB_MOMENTARY, KB_TOGGLE, KB_ONESHOT, KB_ONESHOT };
    kb_mode_t trial[KB_MODS];
    memcpy(trial, modes, sizeof trial);

    for (int line_no = 1; *text; line_no++) {
        char *line = text, *nl = strchr(text, '\n');
        text = nl ? nl + 1 : text + strlen(text);
        if (nl) *nl = '\0';
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        size_t n = strlen(line);
        while (n > 0 && strchr(" \t\r", line[n - 1])) line[--n] = '\0';
        line += strspn(line, " \t");
        if (*line == '\0') continue;

        char *colon = strchr(line, ':');
        int i = -1, m = -1;
        if (colon) {
            char *v = colon + 1 + strspn(colon + 1, " \t");
            while (colon > line && strchr(" \t", colon[-1])) colon--;
            *colon = '\0';
            i = word_index("fn\0shift\0ctrl\0alt", line);
            m = word_index(MODES, v);
        }
        if (i < 0 || m < 0) {
            snprintf(err, errcap, "line %d: cannot use '%.24s' (fn, shift, ctrl, alt: momentary, "
                     "toggle, oneshot)", line_no, line);
            return -EINVAL;
        }
        trial[i] = MODE_ID[m];
    }
    memcpy(modes, trial, sizeof trial);
    return 0;
}

static int try_file(const char *path, kb_mode_t modes[KB_MODS], char *err, size_t errcap)
{
    char buf[1024];
    int fd = path ? open(path, O_RDONLY) : -1;
    if (fd < 0) return -ENOENT;
    size_t n = 0;
    ssize_t r;
    while (n < sizeof buf - 1 && (r = read(fd, buf + n, sizeof buf - 1 - n)) > 0) n += (size_t)r;
    char more;
    int big = n == sizeof buf - 1 && read(fd, &more, 1) > 0;
    close(fd);
    buf[n] = '\0';
    if (big) {
        snprintf(err, errcap, "file longer than %d bytes", (int)sizeof buf - 1);
        return -EFBIG;
    }
    return kb_config_parse(buf, modes, err, errcap);
}

void kb_config_load(const char *data_path, const char *etc_path, kb_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    for (int i = 0; i < KB_MODS; i++) cfg->modes[i] = KB_TOGGLE;

    char board_err[sizeof cfg->refused];
    if (try_file(etc_path, cfg->modes, board_err, sizeof board_err) == 0) cfg->src = KB_SRC_ETC;
    if (try_file(data_path, cfg->modes, cfg->refused, sizeof cfg->refused) == 0)
        cfg->src = KB_SRC_DATA;
}
