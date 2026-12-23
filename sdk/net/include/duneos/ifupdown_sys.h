#pragma once

/*
 * The real files, sockets and ioctls behind ifupdown.h, for the ifup, ifdown and
 * networking programs. Kept apart from the pure part so the host suite never links it.
 */

#include "duneos/ifupdown.h"

typedef struct {
    int sock;
} ifu_sys_t;

/* Opens the control socket and fills io and ops over it. 0, or -errno. */
int ifu_sys_open(ifu_sys_t *sys, const char *prog, ifu_io_t *io, ifu_ops_t *ops);
void ifu_sys_close(ifu_sys_t *sys);

/* app_main of ifup (down == false) and ifdown: arguments from the shell, exit status. */
void ifu_sys_main(const char *prog, bool down);
