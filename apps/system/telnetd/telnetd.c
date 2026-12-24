/*
 * telnetd — the DuneOS shell over TCP (telnet), reusing shell_core. BusyBox's name and
 * flags: telnetd [-p PORT] [-l /bin/sh] [-F] (telnetd_args.c).
 *
 * A network backend like usb_shell / uart_shell: it accepts a TCP connection
 * and hands the socket fd to shell_run(), so the whole shell (editor, pipes,
 * scripting, every tool) works unchanged over the network.
 *
 * Listens on INADDR_ANY → answers on whatever interface has an IP (WiFi or
 * Ethernet RMII). Cleartext, LAN-only, opt-in (ADR 011). SSH is the PSRAM-board
 * upgrade (see backlog).
 */

#define SHELL_BANNER     "DuneOS telnet"
#define SHELL_EOF_ON_ZERO            /* socket read()==0 ⇒ peer closed ⇒ end session */
#include <stdlib.h>
#include "../shell_core/shell_core.c"

#include "duneos/socket.h"
#include "duneos/net.h"
#include <fcntl.h>
#include <unistd.h>
#include <duneos/bin_args.h>
#include "telnetd_args.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>

extern int  usleep(unsigned int useconds);
extern int  duneos_netif_wait_ip(uint32_t timeout_ms);

/* The service keeps no log file and carries none of dlog's code: a failure is one line on
 * stderr and the exit status the supervisor records. */
void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    int argc = duneos_bin_args_flags(ab, sizeof(ab), argv, 8);
    if (argc < 0) { argc = 2; argv[1] = (char *)"-"; }
    if (argc == 0) argc = 1;

    const char *why = TELNETD_USAGE;
    telnetd_args_t args;
    if (telnetd_parse_args(argc, argv, &args) != 0) goto fail;

    /* Started by hand from a serial shell it inherits that console's TTY: rx and rb here would take the serial line. */
    unsetenv("TTY");

    while (duneos_netif_wait_ip(3000) != 0) usleep(500000);

    int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons(args.port);
    a.sin_addr.s_addr = INADDR_ANY;

    why = "cannot listen";
    if (srv < 0 || bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(srv, 1) != 0)
        goto fail;

    for (;;) {
        struct sockaddr_in cli;
        socklen_t cl = sizeof(cli);
        int c = accept(srv, (struct sockaddr *)&cli, &cl);
        if (c < 0) { usleep(200000); continue; }

        unsigned char neg[] = { 255, 251, 1,   /* IAC WILL ECHO              */
                                255, 251, 3,   /* IAC WILL SUPPRESS-GO-AHEAD */
                                255, 253, 3 }; /* IAC DO   SUPPRESS-GO-AHEAD */
        write(c, neg, sizeof(neg));

        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        /* The client answers our negotiation with its own IAC burst; drain it
         * (SO_RCVTIMEO bounds the wait) so those 0xFF/option bytes don't land in
         * the shell as garbage at the first prompt. */
        char drain[64];
        while (read(c, drain, sizeof(drain)) > 0) { /* discard negotiation */ }

        shell_run(c, c);
        close(c);
    }

fail:
    duneos_bin_err("telnetd", why);
    duneos_exit(TELNETD_EXIT_USAGE);
}
