#pragma once

/*
 * The delay a telnet service puts between failed logins, across connections. Pure: the clock
 * is an argument, so the host suite runs it with a fake one. 32-bit millisecond times wrap
 * (about 49 days): every comparison is an unsigned difference, right across the wrap.
 */

#include <stdint.h>

#define AUTH_FREE_FAILS     3u         /* wrong passwords tolerated with no delay */
#define AUTH_DELAY_CAP_MS   60000u
#define AUTH_FORGET_MS      600000u    /* quiet time after which the count starts again */
#define AUTH_TRIES          3          /* passwords per connection */
#define AUTH_LOGIN_MS       60000u     /* login's own timeout */
#define AUTH_LOGIN_KILL_MS  75000u     /* the service's backstop */

/* The exit status of `login`: 0 for a success; 1 + the number of wrong passwords (1..4)
 * otherwise. Anything else (a crash, a kill) counts no wrong password. */
#define AUTH_EXIT_OK     0
#define AUTH_EXIT_BASE   1

typedef struct {
    uint16_t fails;        /* wrong passwords since the last success or quiet period */
    uint32_t last_ms;      /* time of the last one */
} auth_gate_t;

int      auth_exit_for(unsigned wrong);
unsigned auth_exit_wrong(int status);

void     auth_gate_init(auth_gate_t *g);
/* After a connection: `wrong` passwords were refused; `ok` when it ended in a login. */
void     auth_gate_report(auth_gate_t *g, uint32_t now_ms, unsigned wrong, int ok);
/* Milliseconds a new connection must wait: 0 when it may start now. */
uint32_t auth_gate_wait_ms(const auth_gate_t *g, uint32_t now_ms);
/* At each accept: forgets the count once AUTH_FORGET_MS have passed since the last failure. */
void     auth_gate_accept(auth_gate_t *g, uint32_t now_ms);

/* The status of `login` from what waitpid said: the child's exit status when the wait returned
 * its own pid and it exited; -1 for a failed wait, another pid, a signal. Never a success then. */
int      auth_login_verdict(int waited, int pid, int st);
