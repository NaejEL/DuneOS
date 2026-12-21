/*
 * sdk/net/psk_file.c: the one-line WPA2 passphrase reader, from the shipped source and real
 * files. What is pinned: the accepted length and bytes, CR/LF stripping, each refusal's errno,
 * and that the content appears in no output.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/psk_file.h"
#include "tassert.h"

#define SENTINEL "SENTINEL-PSK-not-a-secret"
#define FILE_NAME "psk_test_line.tmp"

static void put(const char *bytes, size_t n)
{
    FILE *f = fopen(FILE_NAME, "wb");
    fwrite(bytes, 1, n, f);
    fclose(f);
}

static void putstr(const char *s) { put(s, strlen(s)); }

static void test_accepted_lines(void)
{
    char out[PSK_FILE_BUF_SIZE];

    putstr("12345678\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), 0);
    CHECK_STR(out, "12345678");

    putstr("12345678\r\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), 0);
    CHECK_STR(out, "12345678");

    putstr("12345678");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), 0);
    CHECK_STR(out, "12345678");

    putstr("with space & symbols!\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), 0);
    CHECK_STR(out, "with space & symbols!");

    char longest[PSK_FILE_MAX_LEN + 3];
    memset(longest, 'x', PSK_FILE_MAX_LEN);
    memcpy(longest + PSK_FILE_MAX_LEN, "\r\n", 2);
    put(longest, PSK_FILE_MAX_LEN + 2);
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), 0);
    CHECK_INT(strlen(out), PSK_FILE_MAX_LEN);
}

static void test_length_limits(void)
{
    char out[PSK_FILE_BUF_SIZE];

    putstr("1234567\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    CHECK_STR(out, "");

    char too_long[80];
    memset(too_long, 'x', 64);
    too_long[64] = '\n';
    put(too_long, 65);
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);

    memset(too_long, 'x', sizeof(too_long));
    put(too_long, sizeof(too_long));
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);

    put("", 0);
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    putstr("\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
}

static void test_non_printable_bytes(void)
{
    char out[PSK_FILE_BUF_SIZE];

    putstr("1234\x01" "5678\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    putstr("1234\t5678\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    putstr("12345678\nsecond line\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    putstr("1234\xc3\xa9" "5678\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EINVAL);
    CHECK_STR(out, "");
}

static void test_missing_and_unreadable_files(void)
{
    char out[PSK_FILE_BUF_SIZE];

    CHECK_INT(psk_file_read("psk_test_absent.tmp", out, sizeof(out)), -ENOENT);
    CHECK_STR(out, "");

    putstr("12345678\n");
    chmod(FILE_NAME, 0);
    if (geteuid() != 0) CHECK_INT(psk_file_read(FILE_NAME, out, sizeof(out)), -EACCES);
    chmod(FILE_NAME, 0600);

    CHECK_INT(psk_file_read(NULL, out, sizeof(out)), -EINVAL);
    CHECK_INT(psk_file_read(FILE_NAME, NULL, 10), -EINVAL);
    CHECK_INT(psk_file_read(FILE_NAME, out, 0), -EINVAL);
}

static void test_a_small_buffer_is_e2big(void)
{
    char out[9];

    putstr("12345678\n");
    CHECK_INT(psk_file_read(FILE_NAME, out, 8), -E2BIG);
    CHECK_INT(psk_file_read(FILE_NAME, out, 9), 0);
    CHECK_STR(out, "12345678");
    CHECK_INT(psk_file_read(FILE_NAME, out, 1), -E2BIG);
    CHECK_STR(out, "");
}

static void test_the_passphrase_is_never_printed(void)
{
    putstr(SENTINEL "\n");

    fflush(stdout);
    fflush(stderr);
    int so = dup(1), se = dup(2);
    FILE *cap = tmpfile();
    dup2(fileno(cap), 1);
    dup2(fileno(cap), 2);

    char out[PSK_FILE_BUF_SIZE];
    int ok = psk_file_read(FILE_NAME, out, sizeof(out));
    char small[4];
    int big = psk_file_read(FILE_NAME, small, sizeof(small));
    putstr("short\n");
    int bad = psk_file_read(FILE_NAME, out, sizeof(out));

    fflush(stdout);
    fflush(stderr);
    dup2(so, 1);
    dup2(se, 2);
    close(so);
    close(se);

    char seen[256];
    rewind(cap);
    size_t n = fread(seen, 1, sizeof(seen) - 1, cap);
    fclose(cap);

    CHECK_INT(ok, 0);
    CHECK_INT(big, -E2BIG);
    CHECK_INT(bad, -EINVAL);
    CHECK_INT(n, 0);
    (void)seen;
}

int main(void)
{
    test_accepted_lines();
    test_length_limits();
    test_non_printable_bytes();
    test_missing_and_unreadable_files();
    test_a_small_buffer_is_e2big();
    test_the_passphrase_is_never_printed();
    unlink(FILE_NAME);
    return t_report("test_psk_file");
}
