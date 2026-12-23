#pragma once

#include <stdint.h>

/*
 * The part of `sleep` that needs neither the kernel nor libdune, so the host suite runs
 * the shipped code (tests/host/test_sleep_cli.c).
 */

#define SLEEP_USAGE "usage: sleep N[smhd]..."

/* BusyBox's operands: a number with an optional fraction and an optional s, m, h or d
 * suffix, added up. Returns 0 with the total in milliseconds, -1 for no operand, a bad
 * operand or a total that does not fit. */
int sleep_parse(int argc, char **argv, uint64_t *ms);
