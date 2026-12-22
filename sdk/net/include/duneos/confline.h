#pragma once

#include <stddef.h>

/*
 * Line reader of the Linux-style configuration files the network services read
 * (hostapd.conf, dnsmasq.conf, interfaces). Pure.
 *
 * Copies the next line of *text into line (NUL-terminated, no newline, a trailing CR
 * stripped) and advances *text past it. 1 for a line, 0 at the end of the text, -E2BIG
 * for a line longer than cap - 1 bytes: it is skipped whole and line holds its start.
 */
int conf_next_line(const char **text, char *line, size_t cap);

/* The first character of the line that is not a space or a tab. */
const char *conf_skip_space(const char *s);

/* Overwrites buf with zeros in a way the optimiser keeps. */
void conf_wipe(void *buf, size_t len);
