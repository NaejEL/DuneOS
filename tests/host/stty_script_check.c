/* Runs the `stty` lines of a board script through the SHIPPED parser, applier and formatter
 * (apps/system/bin/stty/stty_cli.c) on a termios that starts as the console's 115200 8N1, and
 * prints what the board would print. One command per input line; each answer ends with a line
 * holding "--". A refusal prints "REFUSED: <diagnostic>". tools/dbt/tests/
 * test_hal_ll_uart_board_scripts.py compares that output with the script's `status` and `expect`. */
#include <stdio.h>
#include <string.h>
#include <termios.h>

#include "stty_cli.h"

int main(void)
{
    struct termios t;
    memset(&t, 0, sizeof t);
    cfsetspeed(&t, B115200);
    t.c_cflag |= CS8 | CREAD | CLOCAL;

    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        char *argv[16];
        int argc = 0;
        for (char *p = strtok(line, " \t\r\n"); p && argc < 15; p = strtok(NULL, " \t\r\n"))
            argv[argc++] = p;
        argv[argc] = NULL;
        stty_cmd_t c;
        char err[96] = "";
        if (argc < 1 || strcmp(argv[0], "stty") != 0 || stty_parse(argc, argv, &c, err, sizeof err) != 0) {
            printf("REFUSED: %s\n--\n", err);
            continue;
        }
        if (stty_apply(&t, &c, err, sizeof err) != 0) {
            printf("REFUSED: %s\n--\n", err);
            continue;
        }
        char out[1024];
        if (c.op == STTY_SHOW || c.op == STTY_ALL) {
            stty_format(&t, c.op == STTY_ALL, out, sizeof out);
            fputs(out, stdout);
        }
        puts("--");
    }
    return 0;
}
