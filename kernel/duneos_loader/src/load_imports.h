#pragma once

#include <stddef.h>
#include <stdint.h>

#include "duneos/elf.h"

/* LOADER-01: 0, or after logging every undefined, non-weak symbol that
 * resolve_symbol would turn into NULL: -ENOENT when the kernel export table
 * lacks one, else -EACCES when the app's permission bits do not cover one.
 * Allocates nothing. */
int duneos_load_check_imports(const elf32_sym_t *symtab, int symcount,
                              const char *strtab, size_t strtab_size,
                              uint32_t permissions);
