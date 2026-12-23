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

/* One error line to the kernel ring: the service keeps no log file, so it carries none of
 * dlog's code (about 900 B of the RAM-tight exec pool). */
static void fail_log(const char *what, int err)
{
    char rec[64];
    int n = snprintf(rec, sizeof rec, "<3>telnetd: %s errno=%d", what, err);
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    write(fd, rec, (size_t)n);
    close(fd);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    if (argc <= 0) { argc = 1; argv[0] = (char *)"telnetd"; }

    telnetd_args_t args;
    if (telnetd_parse_args(argc, argv, &args) != 0) {
        if (args.bad == '-') duneos_bin_err("telnetd", TELNETD_USAGE);
        else duneos_bin_badopt("telnetd", (char)args.bad, TELNETD_USAGE);
        duneos_exit(TELNETD_EXIT_USAGE);
    }

    while (duneos_netif_wait_ip(3000) != 0) usleep(500000);

    int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv < 0) { fail_log("socket() failed", errno); duneos_exit(2); }

    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons(args.port);
    a.sin_addr.s_addr = INADDR_ANY;

    if (bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0) {
        fail_log("bind failed", errno);
        close(srv); duneos_exit(3);
    }
    if (listen(srv, 1) != 0) {
        fail_log("listen failed", errno);
        close(srv); duneos_exit(4);
    }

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
}
