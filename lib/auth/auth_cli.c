#include "duneos/auth_cli.h"

#include <errno.h>
#include <string.h>

#include "duneos/auth_gate.h"
#include "duneos/sha512.h"

static void say(const auth_io_t *io, const char *s)
{
    io->wr(io->ctx, s, strlen(s));
}

static int past(const auth_io_t *io, uint32_t deadline_ms)
{
    return (int32_t)(io->now_ms(io->ctx) - deadline_ms) >= 0;
}

int auth_prompt(const auth_io_t *io, const char *prompt, tn_line_t *l, int echo, uint32_t deadline_ms)
{
    say(io, prompt);
    tn_line_begin(l, l->buf, l->cap);
    for (;;) {
        uint8_t c = 0;
        int r = io->rd(io->ctx, &c);
        if (r < 0) return -ECONNRESET;
        if (past(io, deadline_ms)) return -ETIMEDOUT;
        if (r == 0) continue;

        char e = 0;
        switch (tn_line_feed(l, c, &e)) {
        case TN_CHAR:  if (echo) io->wr(io->ctx, &e, 1); break;
        case TN_ERASE: if (echo) io->wr(io->ctx, "\b \b", 3); break;
        case TN_DONE:  io->wr(io->ctx, "\r\n", 2); return 0;
        case TN_EOF:   return -ECONNRESET;
        case TN_INTR:  io->wr(io->ctx, "^C\r\n", 4); return -EINTR;
        default:       break;
        }
    }
}

static int wrote_timeout(const auth_io_t *io, int rc)
{
    if (rc == -ETIMEDOUT) say(io, "\r\nLogin timed out\r\n");
    return rc;
}

int auth_login(const auth_io_t *io, const char *shadow, size_t len, const char *user_arg,
               uint32_t timeout_ms)
{
    uint32_t deadline = io->now_ms(io->ctx) + timeout_ms;
    char ubuf[AUTH_USER_CAP + 1], pbuf[AUTH_PW_CAP + 1];
    tn_line_t ln;
    tn_line_init(&ln, ubuf, AUTH_USER_CAP);
    unsigned wrong = 0;

    for (int t = 0; t < AUTH_TRIES; t++) {
        const char *user = user_arg;
        int too_long_user = 0;
        if (!user) {
            tn_line_begin(&ln, ubuf, AUTH_USER_CAP);
            int rc = wrote_timeout(io, auth_prompt(io, "login: ", &ln, 1, deadline));
            if (rc != 0) return auth_exit_for(wrong);
            user = ubuf;
            too_long_user = ln.too_long;
        }
        tn_line_begin(&ln, pbuf, AUTH_PW_CAP);
        int rc = wrote_timeout(io, auth_prompt(io, "Password: ", &ln, 0, deadline));
        if (rc != 0) {
            memset(pbuf, 0, sizeof(pbuf));
            return auth_exit_for(wrong);
        }

        int ok = shadow_verify(shadow, len, user, pbuf) && !ln.too_long && !too_long_user;
        memset(pbuf, 0, sizeof(pbuf));
        if (ok) return AUTH_EXIT_OK;

        wrong++;
        io->pause_ms(io->ctx, AUTH_FAIL_PAUSE_MS);
        say(io, "Login incorrect\r\n");
    }
    return auth_exit_for(wrong);
}

static int ask_secret(const auth_io_t *io, const char *prompt, char *buf, tn_line_t *l,
                      uint32_t deadline)
{
    tn_line_begin(l, buf, AUTH_PW_CAP);
    int rc = auth_prompt(io, prompt, l, 0, deadline);
    if (rc == -ETIMEDOUT) say(io, "passwd: timed out\r\n");
    return rc;
}

int auth_passwd_read(const auth_io_t *io, int old_check, const char *shadow, size_t len,
                     const char *user, const uint8_t salt_rnd[16], char hash[SHADOW_HASH_MAX],
                     uint32_t timeout_ms)
{
    uint32_t deadline = io->now_ms(io->ctx) + timeout_ms;
    char a[AUTH_PW_CAP + 1], b[AUTH_PW_CAP + 1];
    tn_line_t ln;
    tn_line_init(&ln, a, AUTH_PW_CAP);
    int status = 1;

    if (old_check) {
        int ok = 0;
        for (int t = 0; t < AUTH_TRIES && !ok; t++) {
            int rc = ask_secret(io, "Current password: ", a, &ln, deadline);
            if (rc != 0) { status = 2; goto out; }
            ok = shadow_verify(shadow, len, user, a) && !ln.too_long;
            if (!ok) {
                io->pause_ms(io->ctx, AUTH_FAIL_PAUSE_MS);
                say(io, "passwd: authentication failure\r\n");
            }
        }
        if (!ok) goto out;
    }

    if (ask_secret(io, "New password: ", a, &ln, deadline) != 0) { status = 2; goto out; }
    size_t na = ln.n;
    int long_a = ln.too_long;
    if (ask_secret(io, "Retype new password: ", b, &ln, deadline) != 0) { status = 2; goto out; }

    if (long_a || ln.too_long) {
        say(io, "passwd: password too long (63 bytes at most)\r\n");
        goto out;
    }
    if (na == 0) {
        say(io, "passwd: the password cannot be empty\r\n");
        goto out;
    }
    if (na != ln.n || memcmp(a, b, na) != 0) {
        say(io, "passwd: the passwords do not match\r\n");
        goto out;
    }

    char setting[SHA512CRYPT_SALT_MAX + 5];
    sha512crypt_setting(salt_rnd, setting);
    if (sha512crypt(a, setting, hash, SHADOW_HASH_MAX) != 0) {
        say(io, "passwd: cannot hash the password\r\n");
        goto out;
    }
    status = 0;

out:
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    return status;
}
