#pragma once

/*
 * What `login` and `passwd` do, with the terminal behind function pointers so the host suite
 * drives them with a script and a fake clock (tests/host/test_auth.c). The apps supply the
 * real read, write, clock and sleep.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/shadow.h"
#include "duneos/tn_line.h"

typedef struct {
    /* One byte: 1 and *c, 0 when none came in this slice (the caller's read timed out), -1 when
     * the peer closed or the read failed. */
    int      (*rd)(void *ctx, uint8_t *c);
    void     (*wr)(void *ctx, const char *s, size_t n);
    uint32_t (*now_ms)(void *ctx);
    void     (*pause_ms)(void *ctx, uint32_t ms);
    void      *ctx;
} auth_io_t;

#define AUTH_USER_CAP        SHADOW_USER_MAX
#define AUTH_PW_CAP          63
#define AUTH_FAIL_PAUSE_MS   2000u

/* 0 with the line in `l` (check l->too_long), -ETIMEDOUT past `deadline_ms`, -ECONNRESET on end
 * of input or Ctrl-D, -EINTR on Ctrl-C. The line's end is always written as CR LF; the
 * characters only when `echo`. */
int auth_prompt(const auth_io_t *io, const char *prompt, tn_line_t *l, int echo, uint32_t deadline_ms);

/* login: three tries, one hash each. `user_arg` is the operand or NULL to ask. Returns 0 for a
 * success, else auth_exit_for(wrong passwords). Nothing typed is kept: the buffers are cleared. */
int auth_login(const auth_io_t *io, const char *shadow, size_t len, const char *user_arg,
               uint32_t timeout_ms);

/* passwd's prompts. `old_check` asks the current password first (three tries). On success 0
 * and the new sha512crypt hash in `hash`. Otherwise the exit status (1 refused or mismatched, 2
 * timed out or closed) with the reason already written. */
int auth_passwd_read(const auth_io_t *io, int old_check, const char *shadow, size_t len,
                     const char *user, const uint8_t salt_rnd[16], char hash[SHADOW_HASH_MAX],
                     uint32_t timeout_ms);
