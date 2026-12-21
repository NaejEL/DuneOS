#pragma once

#include <stddef.h>

#include "duneos/netmem.h"

/* A step's name, or "?" for a value this tool does not know. */
const char *free_netmem_step_name(unsigned step);

/* True for a record read from the published file that can be printed: the right
 * magic and a count within the table. */
int free_netmem_valid(const netmem_record_t *r);

/* Reads the record published at `path`. 0 when the file is absent, shorter than a
 * record or not valid: the caller prints nothing then. */
int free_netmem_load(const char *path, netmem_record_t *rec);

/* One line for a recorded step: interface, step, internal free before and after,
 * the signed delta and the largest block left. Returns the length written. */
int free_netmem_line(char *out, size_t n, const netmem_entry_t *e);

/* "sockets open N peak M". */
int free_netmem_sockets_line(char *out, size_t n, const netmem_record_t *r);
