#include "tassert.h"
#include "logread_cli.h"

#include <stdio.h>

int main(void)
{
    int follow = 9;
    char *none[] = { "logread" };
    CHECK_INT(logread_parse(1, none, &follow), 0);
    CHECK_INT(follow, 0);
    char *f[] = { "logread", "-f" };
    CHECK_INT(logread_parse(2, f, &follow), 0);
    CHECK_INT(follow, 1);
    char *bad[] = { "logread", "-x" };
    CHECK_INT(logread_parse(2, bad, &follow), 'x');
    char *op[] = { "logread", "telnet" };
    CHECK_INT(logread_parse(2, op, &follow), '-');

    logread_files_t files = { .count = 0 };
    CHECK_INT(logread_add(&files, "wifi.log"), 1);
    CHECK_INT(logread_add(&files, "telnet.log"), 1);
    CHECK_INT(logread_add(&files, "notes.txt"), 0);
    CHECK_INT(logread_add(&files, ".hidden"), 0);
    CHECK_INT(logread_add(&files, "messages.old"), 0);
    CHECK_INT(logread_add(&files, ".log"), 0);
    CHECK_INT(logread_add(&files, "a.log"), 1);
    CHECK_INT(logread_add(&files, "WIFI2.LOG"), 1);
    CHECK_INT(logread_add(&files, "messages"), 1);
    CHECK_INT(logread_add(&files, "messages.0"), 1);
    CHECK_INT((long)files.count, 6);
    CHECK_STR(files.name[0], "WIFI2.LOG");
    CHECK_STR(files.name[1], "a.log");
    CHECK_STR(files.name[2], "messages");
    CHECK_STR(files.name[3], "messages.0");
    CHECK_STR(files.name[4], "telnet.log");
    CHECK_STR(files.name[5], "wifi.log");

    CHECK_INT(logread_resume_offset(100, 100), 100);
    CHECK_INT(logread_resume_offset(100, 250), 100);
    CHECK_INT(logread_resume_offset(100, 40), 0);
    CHECK_INT(logread_resume_offset(100, 0), 0);

    logread_files_t full = { .count = 0 };
    for (int i = 0; i < LOGREAD_MAX_FILES; i++) {
        char name[16];
        snprintf(name, sizeof name, "app%02d.log", i);
        CHECK_INT(logread_add(&full, name), 1);
    }
    CHECK_INT(logread_add(&full, "zz.log"), -1);

    return t_report("test_logread_cli");
}
