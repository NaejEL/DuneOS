#include "kb_config.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CONF_BUF 1024

static const char *const k_names[KB_MODS] = { "fn", "shift", "ctrl", "alt" };

const char *kb_mod_name(int i)
{
    return i >= 0 && i < KB_MODS ? k_names[i] : "";
}

static int parse_mode(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = '\0';
    if (strcmp(s, "momentary") == 0) return KB_MOMENTARY;
    if (strcmp(s, "toggle") == 0) return KB_TOGGLE;
    if (strcmp(s, "oneshot") == 0 || strcmp(s, "one-shot") == 0) return KB_ONESHOT;
    return -1;
}

int kb_config_parse(char *text, kb_mode_t modes[KB_MODS], char *err, size_t errcap)
{
    int line_no = 0;
    for (char *line = text; line && *line; ) {
        line_no++;
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *colon = strchr(line, ':');
        char *name = line;
        while (*name == ' ' || *name == '\t') name++;
        if (colon || *name) {
            if (colon) *colon = '\0';
            char *end = name + strlen(name);
            while (end > name && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = '\0';
            int i = 0;
            while (i < KB_MODS && strcmp(k_names[i], name) != 0) i++;
            if (!colon || i == KB_MODS) {
                snprintf(err, errcap, "line %d: unknown key '%.24s' (fn, shift, ctrl, alt)",
                         line_no, name);
                return -EINVAL;
            }
            int m = parse_mode(colon + 1);
            if (m < 0) {
                snprintf(err, errcap, "line %d: unknown mode for '%s' (momentary, toggle, oneshot)",
                         line_no, name);
                return -EINVAL;
            }
            modes[i] = (kb_mode_t)m;
        }
        line = nl ? nl + 1 : NULL;
    }
    return 0;
}

static int try_file(const char *path, kb_read_fn rd, void *ctx, kb_mode_t modes[KB_MODS],
                    char *err, size_t errcap)
{
    char buf[CONF_BUF];
    if (!path || rd(ctx, path, buf, sizeof buf) < 0) return -ENOENT;
    kb_mode_t trial[KB_MODS];
    memcpy(trial, modes, sizeof trial);
    int rc = kb_config_parse(buf, trial, err, errcap);
    if (rc == 0) memcpy(modes, trial, sizeof trial);
    return rc;
}

void kb_config_load(const char *data_path, const char *etc_path, kb_read_fn rd, void *ctx,
                    kb_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    for (int i = 0; i < KB_MODS; i++) cfg->modes[i] = KB_TOGGLE;

    char board_err[sizeof cfg->refused];
    if (try_file(etc_path, rd, ctx, cfg->modes, board_err, sizeof board_err) == 0)
        cfg->src = KB_SRC_ETC;
    if (try_file(data_path, rd, ctx, cfg->modes, cfg->refused, sizeof cfg->refused) == 0)
        cfg->src = KB_SRC_DATA;
}
