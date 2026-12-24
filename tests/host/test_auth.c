/*
 * TELNET-LOGIN-01: login and passwd, from the SHIPPED lib/auth sources (sha512crypt, shadow,
 * the telnet line reader, the failure gate, the prompts) and apps/system/shell_core/shell_tty.h.
 * The hash vectors were produced by `openssl passwd -6 -salt S` and libxcrypt's crypt(3); every
 * password in this file is invented.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <ftw.h>
#include <unistd.h>

#include "duneos/auth_cli.h"
#include "duneos/auth_files.h"
#include "duneos/auth_gate.h"
#include "duneos/sha512.h"
#include "duneos/shadow.h"
#include "duneos/tn_line.h"
#include "shell_tty.h"
#include "tassert.h"

/* shadow_verify.c is compiled with sha512crypt renamed to this: one call is one hash. */
static int g_hashes;
int counted_crypt(const char *pw, const char *setting, char *out, size_t cap)
{
    g_hashes++;
    return sha512crypt(pw, setting, out, cap);
}

/* ----- sha512 and sha512crypt ------------------------------------------- */

static void hex(const uint8_t *d, char *o)
{
    for (int i = 0; i < 64; i++) sprintf(o + 2 * i, "%02x", d[i]);
}

static void sha_of(const void *p, size_t n, char *o)
{
    sha512_ctx_t c;
    uint8_t d[64];
    sha512_init(&c);
    sha512_update(&c, p, n);
    sha512_final(&c, d);
    hex(d, o);
}

static void test_sha512_digests(void)
{
    char h[129], buf[200];
    sha_of("abc", 3, h);
    CHECK_STR(h, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                 "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    memset(buf, 'a', sizeof(buf));
    sha_of(buf, 0, h);   h[32] = 0; CHECK_STR(h, "cf83e1357eefb8bdf1542850d66d8007");
    sha_of(buf, 111, h); h[32] = 0; CHECK_STR(h, "fa9121c7b32b9e01733d034cfc78cbf6");
    sha_of(buf, 112, h); h[32] = 0; CHECK_STR(h, "c01d080efd492776a1c43bd23dd99d0a");
    sha_of(buf, 128, h); h[32] = 0; CHECK_STR(h, "b73d1929aa615934e61a871596b3f3b3");

    sha512_ctx_t c;
    uint8_t d[64];
    char h2[129];
    sha512_init(&c);
    for (int i = 0; i < 128; i++) sha512_update(&c, "a", 1);
    sha512_final(&c, d);
    hex(d, h2);
    h2[32] = 0;
    CHECK_STR(h2, "b73d1929aa615934e61a871596b3f3b3");
}

typedef struct { const char *pw, *setting, *want; } vec_t;

static void test_crypt_vectors(void)
{
    char p63[64];
    memset(p63, 'p', 63);
    p63[63] = 0;
    const vec_t v[] = {
        { "a", "$6$s$",
          "$6$s$OLVXgZEq4nUOMQHgvkWpsQlLxqSDvtVeUHgTshlKB5dG54bRawyIsWYkx6goXnC06BU0/38CkjhM1OkKDZRFK0" },
        { "", "$6$s$",
          "$6$s$.ZBEl9liET9mKM6jGxl//vp8wOnIJwfkp.7sG2Ahu2q68bf4LasDRE6k5T5NPzLqBFx3oUbMl6xWpBsFfgm6.." },
        { p63, "$6$s$",
          "$6$s$GcTotczD1XBiV5.n8oCosKI0KUMOLAYG6yVHolYf2XzNTnbQQQJ9v2Gdn.gD9WLFS/zVg1eG8Uhfeaf3kNw60." },
        { "Tr0ub4dor&3", "$6$0123456789abcdef$",
          "$6$0123456789abcdef$qyuvBrh3303/TMqALTZatADhsJXNYwV5CagfQDpITVMVeXagfR6LXvFzrp4nYExqIqa8h7vJxFQDNOVMZdjVv1" },
        { "x", "$6$rounds=1000$xy$",
          "$6$rounds=1000$xy$ABumFvS7.iLiSEpqLB7khgSBjfq6Egv2xUugU83GaKnYhh76bMFgPDqU9Q01jafYuzA6Z/iJYRa432uGgjhOA1" },
        { "pw", "$6$rounds=20000$saltsalt$",
          "$6$rounds=20000$saltsalt$P1lI1UNTfwijgARTFrJa1A9HyKCa5Qz7PEUDv0PhXIzJF78im2dmqSDZeLLBYzLZR5N.F7GfGmRLSD440Rmdl/" },
        { "correct horse", "$6$abcdefghijklmnopqrs$",
          "$6$abcdefghijklmnop$q2YZbPhm1LySTIzZVDisu/y2CX1McrFsw529ViOLMxoKT.sfgjBo4aFu.hwtGjEDxRb6mn/TZMj7V4/1AUTLi1" },
        { "caf\xc3\xa9 au lait", "$6$Zz./9$",
          "$6$Zz./9$F1.5tL0z9IJp2R5FhvIcviDo6JhNW0nKaaORwX1lWSJW/VZBxorsJQXnxqeWI86yRUHYusIb9nmtYR9G9JbDM1" },
        { "a", "$6$rounds=5000$s$",
          "$6$rounds=5000$s$OLVXgZEq4nUOMQHgvkWpsQlLxqSDvtVeUHgTshlKB5dG54bRawyIsWYkx6goXnC06BU0/38CkjhM1OkKDZRFK0" },
    };
    char out[SHA512CRYPT_OUT_MAX];
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        CHECK_INT(sha512crypt(v[i].pw, v[i].setting, out, sizeof(out)), 0);
        CHECK_STR(out, v[i].want);
        /* a full hash is a valid setting: it hashes to itself */
        CHECK_INT(sha512crypt(v[i].pw, v[i].want, out, sizeof(out)), 0);
        CHECK_STR(out, v[i].want);
    }
}

static void test_crypt_refusals(void)
{
    char out[SHA512CRYPT_OUT_MAX], p64[65];
    memset(p64, 'q', 64);
    p64[64] = 0;
    CHECK_INT(sha512crypt("a", "$5$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "s", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=999$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=1000000000$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=20001$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=zz$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt("a", "$6$rounds=77777$s$", out, sizeof(out)), -EINVAL);
    CHECK_INT(sha512crypt(p64, "$6$s$", out, sizeof(out)), -E2BIG);
    CHECK_INT(sha512crypt("a", "$6$s$", out, 20), -ERANGE);
}

static void test_salt_setting(void)
{
    uint8_t rnd[16];
    for (int i = 0; i < 16; i++) rnd[i] = (uint8_t)(i * 17);
    char st[SHA512CRYPT_SALT_MAX + 5];
    sha512crypt_setting(rnd, st);
    CHECK_INT(strlen(st), 20);
    CHECK(strncmp(st, "$6$", 3) == 0 && st[19] == '$');
    for (int i = 3; i < 19; i++)
        CHECK(strchr("./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", st[i]) != NULL);
    char out[SHA512CRYPT_OUT_MAX];
    CHECK_INT(sha512crypt("a", st, out, sizeof(out)), 0);
}

/* ----- shadow ----------------------------------------------------------- */

#define H_A "$6$s$OLVXgZEq4nUOMQHgvkWpsQlLxqSDvtVeUHgTshlKB5dG54bRawyIsWYkx6goXnC06BU0/38CkjhM1OkKDZRFK0"

static const char SHADOW[] =
    "daemon:*:20000:0:99999:7:::\n"
    "rootkit:" H_A ":20000:0:99999:7:::\n"
    "root:" H_A ":20000:0:99999:7:::\n"
    "locked:!" H_A ":20000:0:99999:7:::\n"
    "empty::20000:0:99999:7:::\n";

static void test_shadow_lookup(void)
{
    char h[SHADOW_HASH_MAX];
    size_t n = sizeof(SHADOW) - 1;
    CHECK_INT(shadow_lookup(SHADOW, n, "root", h, sizeof(h)), 0);
    CHECK_STR(h, H_A);
    CHECK_INT(shadow_lookup(SHADOW, n, "roo", h, sizeof(h)), -ENOENT);
    CHECK_INT(shadow_lookup(SHADOW, n, "rootx", h, sizeof(h)), -ENOENT);
    CHECK_INT(shadow_lookup(SHADOW, n, "", h, sizeof(h)), -ENOENT);
    CHECK_INT(shadow_lookup(SHADOW, n, "locked", h, sizeof(h)), -EACCES);
    CHECK_INT(shadow_lookup(SHADOW, n, "daemon", h, sizeof(h)), -EACCES);
    CHECK_INT(shadow_lookup(SHADOW, n, "empty", h, sizeof(h)), -EACCES);
    CHECK_INT(shadow_lookup(SHADOW, n, "root", h, 10), -ENAMETOOLONG);
    CHECK_INT(shadow_lookup("", 0, "root", h, sizeof(h)), -ENOENT);
    CHECK_INT(shadow_lookup("root:" H_A, sizeof("root:" H_A) - 1, "root", h, sizeof(h)), 0);
    CHECK(shadow_has_password(SHADOW, n, "root"));
    CHECK(!shadow_has_password(SHADOW, n, "locked"));
    CHECK(!shadow_has_password(SHADOW, n, "nobody"));
    /* only a complete $6$ hash counts */
    CHECK(!shadow_has_password("root:$6$a$b:1:::\n", 17, "root"));
    CHECK(!shadow_has_password("root:$1$abc$xyz:1:::\n", 21, "root"));
    char cut[SHADOW_HASH_MAX + 16];
    int cn = snprintf(cut, sizeof(cut), "root:%.*s:1:::\n", (int)strlen(H_A) - 1, H_A);
    CHECK(!shadow_has_password(cut, (size_t)cn, "root"));
    cn = snprintf(cut, sizeof(cut), "root:%sX:1:::\n", H_A);
    CHECK(!shadow_has_password(cut, (size_t)cn, "root"));
}

static void check_rounds_hash(const char *rounds, int want)
{
    char line[SHADOW_HASH_MAX + 64];
    int n = snprintf(line, sizeof(line), "root:$6$%ssalt$%s:1:::\n", rounds,
                     H_A + sizeof("$6$s$") - 1);
    CHECK_INT(shadow_has_password(line, (size_t)n, "root"), want);
}

static void test_has_password_bounds_rounds(void)
{
    check_rounds_hash("", 1);
    check_rounds_hash("rounds=999$", 0);
    check_rounds_hash("rounds=1000$", 1);
    check_rounds_hash("rounds=5000$", 1);
    check_rounds_hash("rounds=20000$", 1);
    check_rounds_hash("rounds=20001$", 0);
    check_rounds_hash("rounds=999999999$", 0);
    check_rounds_hash("rounds=$", 0);
    check_rounds_hash("rounds=zz$", 0);
    check_rounds_hash("rounds=1000", 0);
}

static int s_yields;
static void count_yield(void) { s_yields++; }

static void test_crypt_yields_inside_the_loop(void)
{
    char out[SHA512CRYPT_OUT_MAX];
    sha512crypt_set_yield(count_yield);
    s_yields = 0;
    CHECK_INT(sha512crypt("a", "$6$s$", out, sizeof(out)), 0);
    CHECK_INT(s_yields, 4);                       /* 5000 rounds: before 1000, 2000, 3000, 4000 */
    s_yields = 0;
    CHECK_INT(sha512crypt("a", "$6$rounds=20000$s$", out, sizeof(out)), 0);
    CHECK_INT(s_yields, 19);
    s_yields = 0;
    CHECK_INT(sha512crypt("a", "$6$rounds=1000$s$", out, sizeof(out)), 0);
    CHECK_INT(s_yields, 0);
    sha512crypt_set_yield(NULL);
    CHECK_INT(sha512crypt("a", "$6$s$", out, sizeof(out)), 0);
    CHECK_INT(s_yields, 0);
}

static void test_shadow_set(void)
{
    char out[1200];
    size_t n = sizeof(SHADOW) - 1;
    int w = shadow_set(SHADOW, n, "root", "$6$n$hash", 20500, out, sizeof(out));
    CHECK(w > 0);
    CHECK_INT((size_t)w, strlen(out));
    CHECK(strstr(out, "daemon:*:20000:0:99999:7:::\n") == out);
    CHECK(strstr(out, "rootkit:") != NULL);
    CHECK(strstr(out, "root:" H_A) == NULL);
    CHECK(strstr(out, "\nroot:$6$n$hash:20500:0:99999:7:::\n") != NULL);
    char h[SHADOW_HASH_MAX];
    CHECK_INT(shadow_lookup(out, (size_t)w, "root", h, sizeof(h)), 0);
    CHECK_STR(h, "$6$n$hash");
    CHECK_INT(shadow_lookup(out, (size_t)w, "rootkit", h, sizeof(h)), 0);
    CHECK_STR(h, H_A);

    w = shadow_set("", 0, "root", "$6$n$hash", -1, out, sizeof(out));
    CHECK_STR(out, "root:$6$n$hash::0:99999:7:::\n");
    CHECK_INT(w, strlen(out));

    CHECK_INT(shadow_set(SHADOW, n, "root", "$6$n$hash", 1, out, 50), -ENOSPC);
    CHECK_INT(shadow_set("", 0, "ro:ot", "x", 1, out, sizeof(out)), -EINVAL);
    CHECK_INT(shadow_set("", 0, "root", "a:b", 1, out, sizeof(out)), -EINVAL);
    CHECK_INT(shadow_set("", 0, "root", "a\nb", 1, out, sizeof(out)), -EINVAL);
    CHECK_INT(shadow_set("", 0, "root", "", 1, out, sizeof(out)), -EINVAL);
}

static void test_verify_same_work(void)
{
    size_t n = sizeof(SHADOW) - 1;
    g_hashes = 0;
    CHECK(shadow_verify(SHADOW, n, "root", "a"));
    CHECK_INT(g_hashes, 1);
    g_hashes = 0;
    CHECK(!shadow_verify(SHADOW, n, "root", "b"));
    CHECK_INT(g_hashes, 1);
    g_hashes = 0;
    CHECK(!shadow_verify(SHADOW, n, "nobody", "a"));
    CHECK_INT(g_hashes, 1);
    g_hashes = 0;
    CHECK(!shadow_verify(SHADOW, n, "locked", "a"));
    CHECK_INT(g_hashes, 1);
    g_hashes = 0;
    CHECK(!shadow_verify(SHADOW, n, "empty", ""));
    CHECK_INT(g_hashes, 1);
    g_hashes = 0;
    CHECK(!shadow_verify("", 0, "root", "a"));
    CHECK_INT(g_hashes, 1);
    /* a password over the bound, and a hash of another scheme, still cost one hash and fail */
    char p64[65];
    memset(p64, 'q', 64);
    p64[64] = 0;
    g_hashes = 0;
    CHECK(!shadow_verify(SHADOW, n, "root", p64));
    CHECK_INT(g_hashes, 2);
    static const char other[] = "root:$1$abc$xyz:1:0:99999:7:::\n";
    g_hashes = 0;
    CHECK(!shadow_verify(other, sizeof(other) - 1, "root", "a"));
    CHECK_INT(g_hashes, 2);
    static const char far[] = "root:$6$rounds=20001$s$OLVXgZEq4nUOMQHgvkWpsQlLxqSDvtVeUHgTshlKB5dG54bRawyIsWYkx6goXnC06BU0/38CkjhM1OkKDZRFK0:1:0:99999:7:::\n";
    g_hashes = 0;
    CHECK(!shadow_verify(far, sizeof(far) - 1, "root", "a"));
    CHECK_INT(g_hashes, 2);
    /* a stored hash that is only a prefix of the right one does not match */
    static const char cut[] = "root:$6$s$OLVXgZEq4nUOMQHgvkWpsQlLxqSDvtVeUHgTshlKB5dG54bRaw:1:0:99999:7:::\n";
    CHECK(!shadow_verify(cut, sizeof(cut) - 1, "root", "a"));
}

/* ----- the telnet line reader ------------------------------------------- */

static int feed_all(tn_line_t *l, const uint8_t *s, size_t n, tn_act_t *last)
{
    int done = 0;
    for (size_t i = 0; i < n; i++) {
        char e;
        tn_act_t a = tn_line_feed(l, s[i], &e);
        if (a == TN_DONE) done++;
        *last = a;
    }
    return done;
}

static void test_line_basic(void)
{
    char b[16];
    tn_line_t l;
    tn_act_t last;
    tn_line_init(&l, b, 8);
    CHECK_INT(feed_all(&l, (const uint8_t *)"root\r\n", 6, &last), 1);
    CHECK_STR(b, "root");
    CHECK_INT(l.too_long, 0);

    tn_line_init(&l, b, 8);
    CHECK_INT(feed_all(&l, (const uint8_t *)"abc\r", 4, &last), 1);
    CHECK_STR(b, "abc");
    CHECK_INT(l.after_cr, 1);
    char e;
    CHECK_INT(tn_line_feed(&l, 0, &e), TN_NONE);
    CHECK_INT(l.after_cr, 0);

    tn_line_init(&l, b, 8);
    CHECK_INT(feed_all(&l, (const uint8_t *)"x\n", 2, &last), 1);
    CHECK_STR(b, "x");
    tn_line_init(&l, b, 8);
    CHECK_INT(feed_all(&l, (const uint8_t *)"\r", 1, &last), 1);
    CHECK_STR(b, "");
}

static void test_line_cr_lf_swallowed_once(void)
{
    char b[16];
    tn_line_t l;
    tn_line_init(&l, b, 8);
    char e;
    CHECK_INT(tn_line_feed(&l, 'a', &e), TN_CHAR);
    CHECK_INT(tn_line_feed(&l, '\r', &e), TN_DONE);
    CHECK_INT(tn_line_feed(&l, '\n', &e), TN_NONE);
    CHECK_INT(tn_line_feed(&l, '\n', &e), TN_DONE);
}

static void test_line_iac(void)
{
    char b[32];
    tn_line_t l;
    tn_act_t last;
    tn_line_init(&l, b, 16);
    /* IAC WILL ECHO, IAC DO SGA, IAC SB TTYPE IS "xx" IAC SE, IAC IAC, then text */
    const uint8_t s[] = { 255, 251, 1, 255, 253, 3, 255, 250, 24, 0, 'x', 'x', 255, 240,
                          255, 255, 'o', 'k', '\r', '\n' };
    CHECK_INT(feed_all(&l, s, sizeof(s), &last), 1);
    CHECK_STR(b, "ok");

    /* a subnegotiation holding 0xff 0xff (an escaped IAC) does not end early */
    tn_line_init(&l, b, 16);
    const uint8_t t[] = { 255, 250, 31, 255, 255, 255, 240, 'h', 'i', '\r', 0 };
    CHECK_INT(feed_all(&l, t, sizeof(t), &last), 1);
    CHECK_STR(b, "hi");

    /* a bare IAC command (NOP) */
    tn_line_init(&l, b, 16);
    const uint8_t u[] = { 'a', 255, 241, 'b', '\n' };
    CHECK_INT(feed_all(&l, u, sizeof(u), &last), 1);
    CHECK_STR(b, "ab");
}

static void test_line_backspace_and_controls(void)
{
    char b[16], e;
    tn_line_t l;
    tn_line_init(&l, b, 8);
    CHECK_INT(tn_line_feed(&l, 8, &e), TN_NONE);
    tn_line_feed(&l, 'a', &e);
    tn_line_feed(&l, 'b', &e);
    CHECK_INT(tn_line_feed(&l, 127, &e), TN_ERASE);
    tn_line_feed(&l, 'c', &e);
    CHECK_INT(tn_line_feed(&l, 1, &e), TN_NONE);
    CHECK_INT(tn_line_feed(&l, 27, &e), TN_NONE);
    CHECK_INT(tn_line_feed(&l, '\r', &e), TN_DONE);
    CHECK_STR(b, "ac");

    tn_line_init(&l, b, 8);
    CHECK_INT(tn_line_feed(&l, 4, &e), TN_EOF);
    tn_line_feed(&l, 'a', &e);
    CHECK_INT(tn_line_feed(&l, 4, &e), TN_NONE);
    CHECK_INT(tn_line_feed(&l, 3, &e), TN_INTR);
}

static void test_line_bound(void)
{
    char b[8], e;
    tn_line_t l;
    tn_line_init(&l, b, 4);
    for (int i = 0; i < 4; i++) CHECK_INT(tn_line_feed(&l, 'a' + i, &e), TN_CHAR);
    CHECK_INT(l.too_long, 0);
    CHECK_INT(tn_line_feed(&l, 'z', &e), TN_NONE);
    CHECK_INT(l.too_long, 1);
    CHECK_INT(tn_line_feed(&l, 8, &e), TN_NONE);   /* an erase cannot hide the overflow */
    CHECK_INT(tn_line_feed(&l, '\r', &e), TN_DONE);
    CHECK_INT(l.too_long, 1);
    CHECK_STR(b, "abcd");

    /* a very long line stays inside the buffer */
    tn_line_init(&l, b, 4);
    for (int i = 0; i < 5000; i++) tn_line_feed(&l, 'k', &e);
    CHECK_INT(l.n, 4);
    CHECK_INT(l.too_long, 1);
}

/* ----- the failure gate, with a fake clock ------------------------------ */

static void test_gate_delays(void)
{
    auth_gate_t g;
    auth_gate_init(&g);
    CHECK_INT(auth_gate_wait_ms(&g, 0), 0);
    auth_gate_report(&g, 1000, 2, 0);
    CHECK_INT(auth_gate_wait_ms(&g, 1000), 0);
    auth_gate_report(&g, 2000, 1, 0);
    CHECK_INT(g.fails, 3);
    CHECK_INT(auth_gate_wait_ms(&g, 2000), 2000);
    CHECK_INT(auth_gate_wait_ms(&g, 3500), 500);
    CHECK_INT(auth_gate_wait_ms(&g, 4000), 0);
    CHECK_INT(auth_gate_wait_ms(&g, 90000), 0);

    auth_gate_report(&g, 5000, 3, 0);     /* 6 */
    CHECK_INT(auth_gate_wait_ms(&g, 5000), 16000);
    auth_gate_report(&g, 6000, 3, 0);     /* 9 */
    CHECK_INT(auth_gate_wait_ms(&g, 6000), 60000);
    auth_gate_report(&g, 7000, 30, 0);
    CHECK_INT(auth_gate_wait_ms(&g, 7000), 60000);
    CHECK_INT(auth_gate_wait_ms(&g, 7000 + 59999), 1);
    CHECK_INT(auth_gate_wait_ms(&g, 7000 + 60000), 0);
}

static void test_gate_success_and_forgetting(void)
{
    auth_gate_t g;
    auth_gate_init(&g);
    auth_gate_report(&g, 100, 3, 0);
    auth_gate_report(&g, 200, 0, 1);
    CHECK_INT(g.fails, 0);
    CHECK_INT(auth_gate_wait_ms(&g, 200), 0);

    auth_gate_report(&g, 1000, 3, 0);
    CHECK_INT(g.fails, 3);
    auth_gate_report(&g, 1000 + AUTH_FORGET_MS + 1, 1, 0);   /* long quiet: starts again */
    CHECK_INT(g.fails, 1);

    /* a connection that ended with no wrong password (timeout, EOF) changes nothing */
    auth_gate_report(&g, 5000, 0, 0);
    CHECK_INT(g.fails, 1);
}

static void test_gate_survives_clock_wrap(void)
{
    auth_gate_t g;
    auth_gate_init(&g);
    uint32_t t = 0xFFFFFF00u;
    auth_gate_report(&g, t, 3, 0);
    CHECK_INT(auth_gate_wait_ms(&g, t + 1000), 1000);          /* now wrapped past 0 */
    CHECK_INT(auth_gate_wait_ms(&g, t + 2000), 0);
    auth_gate_report(&g, t + 10, 3, 0);
    CHECK_INT(auth_gate_wait_ms(&g, t + 10), 16000);
}

static void test_gate_after_days(void)
{
    auth_gate_t g;
    auth_gate_init(&g);
    uint32_t t = 1000;
    auth_gate_report(&g, t, 3, 0);
    /* day 30 of uptime, far beyond 2^31 ms: nobody is locked out */
    uint32_t later = t + 30u * 86400u * 1000u;
    CHECK_INT(auth_gate_wait_ms(&g, later), 0);
    auth_gate_accept(&g, later);
    CHECK_INT(g.fails, 0);
    /* just past 2^31 ms */
    auth_gate_report(&g, t, 3, 0);
    CHECK_INT(auth_gate_wait_ms(&g, t + 0x80000001u), 0);
    auth_gate_accept(&g, t + 0x80000001u);
    CHECK_INT(g.fails, 0);
    /* ten quiet minutes, across the wrap */
    t = 0xFFFFF000u;
    auth_gate_report(&g, t, 3, 0);
    auth_gate_accept(&g, t + AUTH_FORGET_MS - 1);
    CHECK_INT(g.fails, 3);
    auth_gate_accept(&g, t + AUTH_FORGET_MS);
    CHECK_INT(g.fails, 0);
    /* a fresh failure after a long quiet starts the count again */
    auth_gate_report(&g, t, 3, 0);
    auth_gate_report(&g, t + 0x90000000u, 1, 0);
    CHECK_INT(g.fails, 1);
}

static void test_login_verdict_never_fails_open(void)
{
    CHECK_INT(auth_login_verdict(77, 77, 0), 0);                 /* its pid, exit 0 */
    CHECK_INT(auth_login_verdict(77, 77, 2 << 8), 2);            /* two wrong passwords */
    CHECK_INT(auth_login_verdict(-1, 77, 0), -1);                /* waitpid failed, st left at 0 */
    CHECK_INT(auth_login_verdict(-1, 77, 1 << 8), -1);
    CHECK_INT(auth_login_verdict(78, 77, 0), -1);                /* another child's pid */
    CHECK_INT(auth_login_verdict(0, 77, 0), -1);                 /* still running */
    CHECK_INT(auth_login_verdict(77, 77, 9), -1);                /* killed by a signal */
    CHECK_INT(auth_exit_wrong(auth_login_verdict(-1, 77, 0)), 0);
}

static void test_exit_codes(void)
{
    CHECK_INT(auth_exit_for(0), 1);
    CHECK_INT(auth_exit_for(3), 4);
    CHECK_INT(auth_exit_for(9), 4);
    CHECK_INT(auth_exit_wrong(0), 0);
    CHECK_INT(auth_exit_wrong(1), 0);
    CHECK_INT(auth_exit_wrong(4), 3);
    CHECK_INT(auth_exit_wrong(137), 0);
    CHECK_INT(auth_exit_wrong(-1), 0);
}

/* ----- login and passwd over a scripted terminal ------------------------ */

typedef struct {
    const char *in;          /* what the client types */
    size_t      pos, len;
    int         eof_at_end;  /* 1: end of input when the script runs out; 0: silence */
    uint32_t    clock;
    uint32_t    tick;        /* ms added per read slice */
    char        out[1024];
    size_t      outn;
    int         pauses;
    uint32_t    paused_ms;
} term_t;

static int t_rd(void *ctx, uint8_t *c)
{
    term_t *t = ctx;
    t->clock += t->tick;
    if (t->pos < t->len) { *c = (uint8_t)t->in[t->pos++]; return 1; }
    return t->eof_at_end ? -1 : 0;
}
static void t_wr(void *ctx, const char *s, size_t n)
{
    term_t *t = ctx;
    if (t->outn + n < sizeof(t->out)) { memcpy(t->out + t->outn, s, n); t->outn += n; t->out[t->outn] = 0; }
}
static uint32_t t_now(void *ctx) { return ((term_t *)ctx)->clock; }
static void t_pause(void *ctx, uint32_t ms)
{
    term_t *t = ctx;
    t->pauses++;
    t->paused_ms += ms;
    t->clock += ms;
}

static void term_init(term_t *t, const char *in, int eof)
{
    memset(t, 0, sizeof(*t));
    t->in = in;
    t->len = strlen(in);
    t->eof_at_end = eof;
    t->tick = 1;
}
#define IO(t) { t_rd, t_wr, t_now, t_pause, (t) }

static void test_login_success(void)
{
    term_t t;
    term_init(&t, "root\r\na\r\n", 1);
    auth_io_t io = IO(&t);
    g_hashes = 0;
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), 0);
    CHECK_INT(g_hashes, 1);
    CHECK(strstr(t.out, "login: root\r\n") != NULL);
    CHECK(strstr(t.out, "Password: \r\n") != NULL);
    CHECK_INT(t.pauses, 0);
}

static void test_login_never_echoes_the_password(void)
{
    term_t t;
    term_init(&t, "root\r\nsecret-one\r\nroot\r\nsecret-two\r\nroot\r\nsecret-3\r\n", 1);
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(3));
    CHECK(strstr(t.out, "secret") == NULL);
    CHECK(strstr(t.out, "one") == NULL);
}

static void test_login_three_tries_then_gives_up(void)
{
    term_t t;
    term_init(&t, "root\r\nb\r\nroot\r\nc\r\nroot\r\nd\r\nroot\r\na\r\n", 1);
    auth_io_t io = IO(&t);
    g_hashes = 0;
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(3));
    CHECK_INT(g_hashes, 3);                      /* the fourth line, the right password, is never read */
    CHECK_INT(t.pauses, 3);
    CHECK_INT(t.paused_ms, 3 * AUTH_FAIL_PAUSE_MS);
    CHECK(t.pos < t.len);
    int n = 0;
    for (const char *p = t.out; (p = strstr(p, "Login incorrect")) != NULL; p++) n++;
    CHECK_INT(n, 3);
}

static void test_login_unknown_user_looks_the_same(void)
{
    term_t known, unknown;
    term_init(&known, "root\r\nzzz\r\n", 1);
    term_init(&unknown, "nobody\r\nzzz\r\n", 1);
    auth_io_t k = IO(&known), u = IO(&unknown);
    g_hashes = 0;
    CHECK_INT(auth_login(&k, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(1));
    int a = g_hashes;
    g_hashes = 0;
    CHECK_INT(auth_login(&u, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(1));
    CHECK_INT(g_hashes, a);
    CHECK_INT(known.pauses, unknown.pauses);
    CHECK_INT(known.paused_ms, unknown.paused_ms);
    CHECK(strstr(known.out, "Login incorrect\r\n") != NULL);
    CHECK(strstr(unknown.out, "Login incorrect\r\n") != NULL);
    /* what the two clients see differs only by the name they typed */
    CHECK_INT(known.outn - strlen("root"), unknown.outn - strlen("nobody"));
}

static void test_login_user_operand_skips_the_user_prompt(void)
{
    term_t t;
    term_init(&t, "a\r\n", 1);
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, "root", AUTH_LOGIN_MS), 0);
    CHECK(strstr(t.out, "login:") == NULL);
}

static void test_login_overlong_password_is_refused_not_cut(void)
{
    /* 63 'p' then more: the first 63 are the real password of this shadow */
    char pw[64];
    memset(pw, 'p', 63);
    pw[63] = 0;
    char shadow[300];
    char h[SHA512CRYPT_OUT_MAX];
    sha512crypt(pw, "$6$s$", h, sizeof(h));
    snprintf(shadow, sizeof(shadow), "root:%s:1:0:99999:7:::\n", h);

    char line[200];
    snprintf(line, sizeof(line), "root\r\n%sXYZ\r\n", pw);
    term_t t;
    term_init(&t, line, 1);
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, shadow, strlen(shadow), NULL, AUTH_LOGIN_MS), auth_exit_for(1));

    snprintf(line, sizeof(line), "root\r\n%s\r\n", pw);
    term_init(&t, line, 1);
    CHECK_INT(auth_login(&io, shadow, strlen(shadow), NULL, AUTH_LOGIN_MS), 0);
}

static void test_login_overlong_user_is_refused(void)
{
    char line[200];
    memset(line, 'r', 100);
    strcpy(line + 100, "\r\na\r\n");
    term_t t;
    term_init(&t, line, 1);
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(1));
}

static void test_login_timeout_on_a_silent_client(void)
{
    term_t t;
    term_init(&t, "", 0);
    t.tick = 100;
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(0));
    CHECK(t.clock >= AUTH_LOGIN_MS && t.clock < AUTH_LOGIN_MS + 1000);
    CHECK(strstr(t.out, "Login timed out") != NULL);
    CHECK_INT(t.pauses, 0);
}

static void test_login_timeout_keeps_the_count_of_wrong_passwords(void)
{
    term_t t;
    term_init(&t, "root\r\nb\r\n", 0);
    t.tick = 100;
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(1));
}

static void test_login_timeout_is_absolute(void)
{
    /* a client that types one byte at a time never gets past the deadline */
    char line[400];
    memset(line, 'a', sizeof(line) - 1);
    line[sizeof(line) - 1] = 0;
    term_t t;
    term_init(&t, line, 0);
    t.tick = 1000;
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(0));
    CHECK(t.clock < AUTH_LOGIN_MS + 2000);
}

static void test_login_disconnect_and_interrupt(void)
{
    term_t t;
    term_init(&t, "roo", 1);
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(0));
    term_init(&t, "root\r\n\x03", 1);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), auth_exit_for(0));
}

static void test_login_handles_telnet_bytes(void)
{
    term_t t;
    /* the client's negotiation reply arrives in the middle of the exchange, and Enter is CR NUL */
    term_init(&t, "\xff\xfb\x18" "root\r\0\xff\xfd\x01" "a\r\0", 1);
    t.len = 3 + 4 + 2 + 3 + 1 + 2;
    auth_io_t io = IO(&t);
    CHECK_INT(auth_login(&io, SHADOW, sizeof(SHADOW) - 1, NULL, AUTH_LOGIN_MS), 0);
}

static void test_passwd_new_password(void)
{
    term_t t;
    term_init(&t, "newpass-xyz\r\nnewpass-xyz\r\n", 1);
    auth_io_t io = IO(&t);
    uint8_t salt[16];
    for (int i = 0; i < 16; i++) salt[i] = (uint8_t)(i + 1);
    char hash[SHADOW_HASH_MAX], out[SHA512CRYPT_OUT_MAX];
    CHECK_INT(auth_passwd_read(&io, 0, SHADOW, sizeof(SHADOW) - 1, "root", salt, hash, 120000), 0);
    CHECK(strncmp(hash, "$6$", 3) == 0);
    CHECK_INT(sha512crypt("newpass-xyz", hash, out, sizeof(out)), 0);
    CHECK_STR(out, hash);
    CHECK(strstr(t.out, "newpass") == NULL);
    CHECK(strstr(t.out, "Current password") == NULL);
}

static void test_passwd_refusals(void)
{
    uint8_t salt[16] = { 0 };
    char hash[SHADOW_HASH_MAX];
    term_t t;
    auth_io_t io = IO(&t);
    term_init(&t, "\r\n\r\n", 1);
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 1);
    CHECK(strstr(t.out, "cannot be empty") != NULL);
    term_init(&t, "one\r\ntwo\r\n", 1);
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 1);
    CHECK(strstr(t.out, "do not match") != NULL);
    term_init(&t, "abc\r\nabcd\r\n", 1);
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 1);

    char longpw[100];
    memset(longpw, 'k', 70);
    longpw[70] = 0;
    char line[300];
    snprintf(line, sizeof(line), "%s\r\n%s\r\n", longpw, longpw);
    term_init(&t, line, 1);
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 1);
    CHECK(strstr(t.out, "too long") != NULL);

    term_init(&t, "only-once\r\n", 1);
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 2);
}

static void test_passwd_old_password_from_a_remote_session(void)
{
    uint8_t salt[16] = { 9 };
    char hash[SHADOW_HASH_MAX];
    term_t t;
    auth_io_t io = IO(&t);

    term_init(&t, "a\r\nnew-one\r\nnew-one\r\n", 1);
    g_hashes = 0;
    CHECK_INT(auth_passwd_read(&io, 1, SHADOW, sizeof(SHADOW) - 1, "root", salt, hash, 120000), 0);
    CHECK(strstr(t.out, "Current password: ") != NULL);
    CHECK(strstr(t.out, "New password: ") != NULL);
    CHECK(strstr(t.out, "new-one") == NULL);

    term_init(&t, "x\r\ny\r\nz\r\nnew-one\r\nnew-one\r\n", 1);
    g_hashes = 0;
    CHECK_INT(auth_passwd_read(&io, 1, SHADOW, sizeof(SHADOW) - 1, "root", salt, hash, 120000), 1);
    CHECK_INT(g_hashes, 3);
    CHECK_INT(t.pauses, 3);
    CHECK(strstr(t.out, "New password") == NULL);
}

static void test_passwd_timeout(void)
{
    uint8_t salt[16] = { 0 };
    char hash[SHADOW_HASH_MAX];
    term_t t;
    auth_io_t io = IO(&t);
    term_init(&t, "", 0);
    t.tick = 1000;
    CHECK_INT(auth_passwd_read(&io, 0, "", 0, "root", salt, hash, 120000), 2);
    CHECK(t.clock >= 120000);
}

/* ----- the terminal file a shell lends ---------------------------------- */

static void test_tty_file(void)
{
    char name[32], line[24];
    CHECK_INT(shell_tty_name(name, sizeof(name), 7), 0);
    CHECK_STR(name, "/tmp/.tty.7");
    volatile size_t tiny = 8;
    CHECK_INT(shell_tty_name(name, tiny, 7), -1);
    CHECK_INT(shell_tty_format(line, sizeof(line), 5, 5, 1), 6);
    CHECK_STR(line, "5 5 1\n");
    int i = 0, o = 0, r = 9;
    CHECK_INT(shell_tty_parse(line, &i, &o, &r), 0);
    CHECK_INT(i, 5); CHECK_INT(o, 5); CHECK_INT(r, 1);
    CHECK_INT(shell_tty_parse("12 34 0", &i, &o, &r), 0);
    CHECK_INT(i, 12); CHECK_INT(o, 34); CHECK_INT(r, 0);
    CHECK_INT(shell_tty_parse("", &i, &o, &r), -1);
    CHECK_INT(shell_tty_parse("5 5\n", &i, &o, &r), -1);
    CHECK_INT(shell_tty_parse("5,5,1\n", &i, &o, &r), -1);
    CHECK_INT(shell_tty_parse("5 5 2\n", &i, &o, &r), -1);
    CHECK_INT(shell_tty_parse("-1 5 1\n", &i, &o, &r), -1);
    CHECK_INT(shell_tty_parse("5 5 1 junk\n", &i, &o, &r), -1);
}

static void test_tty_claims_only_passwd(void)
{
    CHECK(shell_tty_claims("/bin/passwd.dap"));
    CHECK(shell_tty_claims("/sd/bin/passwd"));
    CHECK(shell_tty_claims("passwd"));
    CHECK(!shell_tty_claims("/bin/login.dap"));
    CHECK(!shell_tty_claims("/bin/passwd2.dap"));
    CHECK(!shell_tty_claims("/bin/mypasswd.dap"));
    CHECK(!shell_tty_claims("/bin/ls.dap"));
}

/* ----- the files --------------------------------------------------------- */

static int rm_one(const char *p, const struct stat *sb, int flag, struct FTW *w)
{
    (void)sb; (void)flag; (void)w;
    return remove(p);
}

static void mk_root(char *root, size_t cap)
{
    const char *base = getenv("TMPDIR");
    snprintf(root, cap, "%s/dune-auth-XXXXXX", base && *base ? base : "/tmp");
    if (!mkdtemp(root)) root[0] = 0;
}

static void drop_root(const char *root)
{
    nftw(root, rm_one, 8, FTW_DEPTH | FTW_PHYS);
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static void test_files_load_and_store(void)
{
    char root[200];
    mk_root(root, sizeof(root));
    CHECK(root[0] != 0);
    char p[400], buf[SHADOW_FILE_MAX + 1];
    size_t len = 0;

    snprintf(p, sizeof(p), "%s/data", root); mkdir(p, 0700);
    snprintf(p, sizeof(p), "%s/etc", root);  mkdir(p, 0700);

    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), -ENOENT);

    snprintf(p, sizeof(p), "%s/etc/shadow", root);
    put(p, "root:*:1:0:99999:7:::\n");
    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), 0);
    CHECK_STR(buf, "root:*:1:0:99999:7:::\n");
    CHECK_INT(len, strlen(buf));

    {
        static char big[SHADOW_FILE_MAX + 2];
        memset(big, 'x', sizeof(big) - 1);
        CHECK_INT(auth_shadow_store(root, big, SHADOW_FILE_MAX + 1), -EFBIG);
    }
    CHECK_INT(auth_shadow_store(root, "root:$6$a$b:2:0:99999:7:::\n", strlen("root:$6$a$b:2:0:99999:7:::\n")), 0);
    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), 0);   /* /data wins over /etc */
    CHECK_STR(buf, "root:$6$a$b:2:0:99999:7:::\n");

    snprintf(p, sizeof(p), "%s/data/etc/shadow.tmp", root);
    CHECK(access(p, F_OK) != 0);
    snprintf(p, sizeof(p), "%s/data/etc/shadow", root);
    struct stat st;
    CHECK_INT(stat(p, &st), 0);
    CHECK_INT(st.st_mode & 0777, 0600);
    snprintf(p, sizeof(p), "%s/data/etc/passwd", root);
    FILE *f = fopen(p, "r");
    CHECK(f != NULL);
    if (f) {
        char l[64] = "";
        if (!fgets(l, sizeof(l), f)) l[0] = 0;
        fclose(f);
        CHECK_STR(l, "root:x:0:0:root:/:/bin/sh\n");
    }

    /* a second store replaces the first whole, and leaves a passwd the owner edited alone */
    put(p, "root:x:0:0:Board owner:/:/bin/sh\n");
    CHECK_INT(auth_shadow_store(root, "root:$6$c$d:3:0:99999:7:::\n", strlen("root:$6$c$d:3:0:99999:7:::\n")), 0);
    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), 0);
    CHECK_STR(buf, "root:$6$c$d:3:0:99999:7:::\n");
    f = fopen(p, "r");
    if (f) {
        char l[64] = "";
        if (!fgets(l, sizeof(l), f)) l[0] = 0;
        fclose(f);
        CHECK_STR(l, "root:x:0:0:Board owner:/:/bin/sh\n");
    }
    drop_root(root);
}

static void test_files_a_failed_write_keeps_the_old_file(void)
{
    char root[200];
    mk_root(root, sizeof(root));
    CHECK(root[0] != 0);
    char p[400], buf[SHADOW_FILE_MAX + 1];
    size_t len = 0;
    snprintf(p, sizeof(p), "%s/data", root); mkdir(p, 0700);
    CHECK_INT(auth_shadow_store(root, "root:$6$a$b:2:0:99999:7:::\n", strlen("root:$6$a$b:2:0:99999:7:::\n")), 0);

    /* the temporary name is taken by a directory: the write cannot start, the old file stays */
    snprintf(p, sizeof(p), "%s/data/etc/shadow.tmp", root);
    CHECK_INT(mkdir(p, 0700), 0);
    CHECK(auth_shadow_store(root, "root:$6$z$z:9:0:99999:7:::\n", strlen("root:$6$z$z:9:0:99999:7:::\n")) != 0);
    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), 0);
    CHECK_STR(buf, "root:$6$a$b:2:0:99999:7:::\n");
    drop_root(root);
}

static void test_files_too_big(void)
{
    char root[200];
    mk_root(root, sizeof(root));
    CHECK(root[0] != 0);
    char p[400], buf[SHADOW_FILE_MAX + 1];
    size_t len = 0;
    snprintf(p, sizeof(p), "%s/etc", root); mkdir(p, 0700);
    snprintf(p, sizeof(p), "%s/etc/shadow", root);
    FILE *f = fopen(p, "w");
    for (int i = 0; i < 2000; i++) fputc('x', f);
    fclose(f);
    CHECK_INT(auth_shadow_load(root, buf, sizeof(buf), &len), -EFBIG);
    drop_root(root);
}

int main(void)
{
    test_sha512_digests();
    test_crypt_vectors();
    test_crypt_refusals();
    test_salt_setting();
    test_shadow_lookup();
    test_shadow_set();
    test_verify_same_work();
    test_line_basic();
    test_line_cr_lf_swallowed_once();
    test_line_iac();
    test_line_backspace_and_controls();
    test_line_bound();
    test_gate_delays();
    test_gate_success_and_forgetting();
    test_gate_survives_clock_wrap();
    test_gate_after_days();
    test_has_password_bounds_rounds();
    test_crypt_yields_inside_the_loop();
    test_login_verdict_never_fails_open();
    test_exit_codes();
    test_login_success();
    test_login_never_echoes_the_password();
    test_login_three_tries_then_gives_up();
    test_login_unknown_user_looks_the_same();
    test_login_user_operand_skips_the_user_prompt();
    test_login_overlong_password_is_refused_not_cut();
    test_login_overlong_user_is_refused();
    test_login_timeout_on_a_silent_client();
    test_login_timeout_keeps_the_count_of_wrong_passwords();
    test_login_timeout_is_absolute();
    test_login_disconnect_and_interrupt();
    test_login_handles_telnet_bytes();
    test_passwd_new_password();
    test_passwd_refusals();
    test_passwd_old_password_from_a_remote_session();
    test_passwd_timeout();
    test_tty_file();
    test_tty_claims_only_passwd();
    test_files_load_and_store();
    test_files_a_failed_write_keeps_the_old_file();
    test_files_too_big();
    return t_report("test_auth");
}
