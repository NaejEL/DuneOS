/*
 * telnetd — the DuneOS shell over TCP (telnet), reusing shell_core. BusyBox's name and
 * flags: telnetd [-p PORT] [-b ADDR] [-l /bin/login] [-F] (telnetd_args.c).
 *
 * A network backend like usb_shell / uart_shell: it accepts a TCP connection, runs /bin/login
 * on it (BusyBox's telnetd does the same), and only on a success hands the socket fd to
 * shell_run(), so the whole shell (editor, pipes, scripting, every tool) works unchanged over
 * the network. It does not start while no password is set (`passwd`).
 *
 * Cleartext: the password crosses the network as typed. Trusted networks only (ADR 011). SSH is
 * the PSRAM-board upgrade (see backlog).
 */

#define SHELL_BANNER     "DuneOS telnet"
#define SHELL_EOF_ON_ZERO            /* socket read()==0 ⇒ peer closed ⇒ end session */
#include <stdlib.h>
#define SHELL_TTY_REMOTE 1           /* the terminal passwd is lent is a socket */
#include "../shell_core/shell_core.c"

#include "duneos/socket.h"
#include "duneos/net.h"
#include <fcntl.h>
#include <unistd.h>
#include <duneos/bin_args.h>
#include "telnetd_args.h"
#include "duneos/auth_files.h"
#include "duneos/auth_gate.h"
#include "duneos/shadow.h"
#include "duneos/spawn_core.h"
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

extern int  usleep(unsigned int useconds);
extern int  duneos_netif_wait_ip(uint32_t timeout_ms);
extern int  duneos_spawn(int *pid, const char *file, const duneos_spawn_req_t *req);

#define TELNETD_NO_PASSWORD "no password set, run passwd first"
#define TELNETD_LOGIN_FILE  "/bin/login.dap"

/* On the stack, for the length of the check: nothing of the hash file stays resident. */
static __attribute__((noinline)) int password_is_set(void)
{
    char text[SHADOW_FILE_MAX + 1];
    size_t len = 0;
    int ok = auth_shadow_load("", text, sizeof(text), &len) == 0 &&
             shadow_has_password(text, len, "root");
    memset(text, 0, sizeof(text));
    return ok;
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

/* /bin/login on the connection: its input, output and errors are the socket. Its exit status
 * is the verdict, and only a wait that returned the child's own pid with an exit of 0 is a
 * success; a client that stays silent is killed after AUTH_LOGIN_KILL_MS. -2 when the program
 * could not run, -1 for anything that is not a plain exit. The client's own negotiation
 * answers are read, and dropped, by the login's line reader. */
static int run_login(int c)
{
    char *argv[] = { (char *)"login", NULL };
    duneos_spawn_action_t act[3];
    for (int fd = 0; fd < 3; fd++) {
        act[fd].kind  = DUNEOS_SPAWN_ACT_DUP2;
        act[fd].fd    = fd;
        act[fd].src   = c;
        act[fd].oflag = 0;
        act[fd].mode  = 0;
        act[fd].path  = NULL;
    }
    duneos_spawn_req_t req = { .argv = argv, .actions = act, .n_actions = 3 };
    int pid = 0;
    if (duneos_spawn(&pid, TELNETD_LOGIN_FILE, &req) != 0) return -2;

    uint32_t start = now_ms();
    int st = 0;
    for (;;) {
        int r = waitpid(pid, &st, WNOHANG);
        if (r != 0) return auth_login_verdict(r, pid, st);
        if (now_ms() - start >= AUTH_LOGIN_KILL_MS) {
            kill(pid, SIGKILL);
            r = waitpid(pid, &st, 0);
            return auth_login_verdict(r, pid, st);
        }
        usleep(50000);
    }
}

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

    if (!password_is_set()) {
        duneos_bin_err("telnetd", TELNETD_NO_PASSWORD);
        duneos_exit(0);
    }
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
    if (args.has_addr) memcpy(&a.sin_addr.s_addr, args.addr, sizeof(args.addr));

    why = "cannot listen";
    if (srv < 0 || bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(srv, 1) != 0)
        goto fail;

    auth_gate_t gate;
    auth_gate_init(&gate);

    for (;;) {
        struct sockaddr_in cli;
        socklen_t cl = sizeof(cli);
        int c = accept(srv, (struct sockaddr *)&cli, &cl);
        if (c < 0) { usleep(200000); continue; }

        auth_gate_accept(&gate, now_ms());
        uint32_t hold = auth_gate_wait_ms(&gate, now_ms());
        if (hold > 0) {
            static const char later[] = "Try again later\r\n";
            write(c, later, sizeof(later) - 1);
            close(c);
            continue;
        }

        unsigned char neg[] = { 255, 251, 1,   /* IAC WILL ECHO              */
                                255, 251, 3,   /* IAC WILL SUPPRESS-GO-AHEAD */
                                255, 253, 3 }; /* IAC DO   SUPPRESS-GO-AHEAD */
        write(c, neg, sizeof(neg));

        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        int status = run_login(c);
        if (status == -2) write(c, "login unavailable\r\n", 19);
        auth_gate_report(&gate, now_ms(), auth_exit_wrong(status), status == AUTH_EXIT_OK);
        if (status == AUTH_EXIT_OK) shell_run(c, c);
        close(c);
    }

fail:
    duneos_bin_err("telnetd", why);
    duneos_exit(TELNETD_EXIT_USAGE);
}
