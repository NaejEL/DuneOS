#pragma once

/*
 * route's pure half: the kernel's route table file (Linux's /proc/net/route layout) as the
 * `route -n` table of net-tools. Host-tested as shipped (tests/host/test_route_fmt.c).
 */

#include <stddef.h>

#define ROUTE_USAGE "usage: route [-n]"

/* The text of /proc/net/route into "Kernel IP routing table", the column header and one
 * row per route. Rows that are not complete are skipped. Returns the length written
 * (every line ended by CR LF), truncated to fit cap with a terminating NUL. */
size_t route_format_table(const char *proc_text, char *out, size_t cap);
