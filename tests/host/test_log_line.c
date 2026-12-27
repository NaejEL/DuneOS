/*
 * One line of ESP-IDF's log (platform/esp_idf/log/log_line.c, shipped): the console gets it as it
 * is, the dmesg ring gets an error or a warning without ESP-IDF's prefix, and nothing else.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "log_line.h"
#include "tassert.h"

static char s_console[1024];
static char s_ring[1024];
static int  s_nest;

static void say(char level, const char *tag, const char *fmt, ...);

static void ring(char level, const char *tag, const char *text)
{
    size_t at = strlen(s_ring);
    snprintf(s_ring + at, sizeof(s_ring) - at, "%c|%s|%s", level, tag, text);
}

static void console(const char *text, size_t n)
{
    strncat(s_console, text, n);
    if (s_nest) {
        s_nest = 0;
        say('W', "nested", "W (%u) %s: a second writer while the first holds the buffer\n", 2u, "nested");
    }
}

static const log_line_ops_t s_ops = { console, ring };

static void say(char level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_line(&s_ops, level, tag, fmt, ap);
    va_end(ap);
}

static void clear(void) { s_console[0] = s_ring[0] = '\0'; }

static void test_what_goes_where(void)
{
    clear();
    say('I', "heap_init", "I (%u) %s: %d KiB free\n", 12u, "heap_init", 300);
    CHECK_STR(s_console, "I (12) heap_init: 300 KiB free\n");
    CHECK_STR(s_ring, "");
    clear();
    say('E', "gdma", "E (%u) %s: no channel\n", 40u, "gdma");
    CHECK_STR(s_console, "E (40) gdma: no channel\n");
    CHECK_STR(s_ring, "E|gdma|no channel\n");
    clear();
    say('W', "wifi", "W (%u) wifi:<ba-add>idx:%d\n", 7u, 1);   /* the WiFi library's own format */
    CHECK_STR(s_ring, "W|wifi|<ba-add>idx:1\n");
    clear();
    log_line_console(&s_ops, "E (%u) %s: %s", 41u, "duneos/vfs", "an error of the kernel's own\n");
    CHECK_STR(s_console, "E (41) duneos/vfs: an error of the kernel's own\n");
    CHECK_STR(s_ring, "");
}

static void test_a_text_with_no_prefix_is_kept_whole(void)
{
    clear();
    say('E', "x", "assoc fail\n");
    CHECK_STR(s_ring, "E|x|assoc fail\n");
    clear();
    say('E', "x", "E (12) y: other tag\n");
    CHECK_STR(s_ring, "E|x|y: other tag\n");
    clear();
    say('E', NULL, "E (12\n");
    CHECK_STR(s_ring, "E||E (12\n");
    clear();
    say('E', "x", "%s", "");
    CHECK_STR(s_console, "");
}

static void test_the_length(void)
{
    char big[400];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    clear();
    say('I', "t", "%s\n", big);
    CHECK_INT(strlen(s_console), 255);
    CHECK(s_console[254] == '\n');
    clear();
    big[254] = '\0';
    say('I', "t", "%s\n", big);
    CHECK_INT(strlen(s_console), 255);
    CHECK(strncmp(s_console, big, 254) == 0 && s_console[254] == '\n');
}

static void test_a_second_writer_still_gets_a_line_out(void)
{
    clear();
    s_nest = 1;
    say('E', "first", "E (%u) %s: holds the buffer\n", 1u, "first");
    CHECK(strstr(s_console, "E (1) first: holds the buffer\n") == s_console);
    CHECK(strstr(s_console, "W (2) nested: a second") != NULL);
    CHECK(s_console[strlen(s_console) - 1] == '\n');
    CHECK(strstr(s_ring, "E|first|holds the buffer\n") != NULL);
}

int main(void)
{
    test_what_goes_where();
    test_a_text_with_no_prefix_is_kept_whole();
    test_the_length();
    test_a_second_writer_still_gets_a_line_out();
    return t_report("test_log_line");
}
