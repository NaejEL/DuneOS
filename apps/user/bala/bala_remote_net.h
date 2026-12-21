#pragma once

/*
 * The device half of the web remote: the HTTP server, the interface list, the entropy
 * call and the command path into the control thread. The main task is the only caller: it
 * puts the server's sockets in its own wait (bala_remote_net_fds), and services the ready
 * ones after it (bala_remote_net_service). The control thread never touches any of this.
 */

#include <stdbool.h>
#include <stdint.h>
#include <sys/select.h>

#include "bala_remote.h"

/* Allocates the remote's state from the app's pool and ties it to the control thread `run`;
 * the HTTP server itself is allocated when the listener opens and freed when it closes.
 * NULL when the pool has no room. */
bala_remote_t *bala_remote_net_init(bala_run_t *run, uint16_t port);

/* The two line writers the app provides: one line to the klog, one to stdout. */
void bala_klog_line(void *ctx, const char *line);
void bala_out_line(void *ctx, const char *line);

/* Adds the server's sockets while it listens; raises *maxfd. */
void bala_remote_net_fds(fd_set *rd, fd_set *wr, int *maxfd);

/* True while a page is being streamed: the caller then waits a few milliseconds, not a tick. */
bool bala_remote_net_busy(void);

/* Services the fds the main task's wait marked ready; the number of requests answered. */
int bala_remote_net_service(fd_set *rd, fd_set *wr);

/* The battery percent of the snapshot battery_daemon publishes, or -1 when absent or invalid. */
int bala_remote_net_battery(void);

/* Closes the listener and every connection. */
void bala_remote_net_close(void);
