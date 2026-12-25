#pragma once

/*
 * fd 0 of a child of a terminal's owner (ADR 087). Each call answers true when the terminal
 * served the call and fills *rc (and errno on a failure), false when fd 0 is what it always
 * was and the caller goes on to the file descriptor table. A task whose shell owns no
 * terminal, the owner itself and a task with no shell are never served; a child of another
 * shell is, with end of input.
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/select.h>
#include <sys/types.h>

bool duneos_tty_stdin_read(void *buf, size_t n, ssize_t *rc);
bool duneos_tty_stdin_fcntl(int cmd, int arg, int *rc);
bool duneos_tty_stdin_ioctl(int cmd, void *arg, int *rc);
bool duneos_tty_stdin_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv, int *rc);
