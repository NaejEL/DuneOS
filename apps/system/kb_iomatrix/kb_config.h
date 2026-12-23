#pragma once

/*
 * kb_iomatrix's configuration: one `name: mode` line per sticky modifier (fn, shift, ctrl,
 * alt; mode momentary, toggle or oneshot). The board ships /etc/kb_iomatrix/config.yaml; the
 * user's copy in /data/kb_iomatrix/config.yaml is read over it: a modifier it does not name keeps the board's mode, so it is edited on the device and
 * survives a reflash. A key outside the four modifiers, or a mode that is not momentary, toggle or oneshot, is refused by name; a refused user file
 * is reported and the board's copy is used instead. Pure but for the one read callback, so
 * the host suite runs the shipped loader (tests/host/test_kb_config.c).
 */

#include <stddef.h>

#define KB_MODS 4   /* fn, shift, ctrl, alt: the index of a modifier */

typedef enum { KB_MOMENTARY, KB_TOGGLE, KB_ONESHOT } kb_mode_t;

typedef enum {
    KB_SRC_DEFAULT = 0,   /* no file: every modifier toggles */
    KB_SRC_DATA,
    KB_SRC_ETC,
} kb_src_t;

typedef struct {
    kb_mode_t modes[KB_MODS];
    kb_src_t  src;
    char      refused[96];   /* why the /data file was not used; "" when it was */
} kb_config_t;

/* Reads path into buf (cap bytes, NUL-terminated): the length, or -errno. */
typedef int (*kb_read_fn)(void *ctx, const char *path, char *buf, size_t cap);

const char *kb_mod_name(int i);

/* 0, or -EINVAL with err naming the line and the key. modes[] holds the defaults on entry. */
int kb_config_parse(char *text, kb_mode_t modes[KB_MODS], char *err, size_t errcap);

/* Fills cfg from etc_path, then data_path over it, over the defaults. Never fails. */
void kb_config_load(const char *data_path, const char *etc_path, kb_read_fn rd, void *ctx,
                    kb_config_t *cfg);
