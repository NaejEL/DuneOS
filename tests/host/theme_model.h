#pragma once

/*
 * A host stand-in for /share/themes.bin: the SHIPPED sdk/ui/ui_themes.c, compiled in
 * theme_model.c with open/read/close/malloc redirected to an in-memory file and a
 * counter. The tests build the file's bytes themselves, from the table dbt reads.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/ui_themes.h"

#define THEME_MODEL_IMAGE_MAX 4096

/* Serve `img` as the theme file; NULL is "no file". */
void theme_model_set(const uint8_t *img, size_t len);

/* The file dbt writes: header, then every row of ui_themes_table.h, then `extra`
 * if not NULL. `version` goes in the header as given. Returns the length. */
size_t theme_model_image(uint8_t *out, size_t cap, uint8_t version,
                         const ui_theme_def_t *extra);

/* Serve the table's file with the current version. */
void theme_model_use_table(void);

/* Counting stand-ins ui_themes.c's malloc, calloc and realloc are redirected to. */
void *model_malloc(size_t n);
void *model_calloc(size_t n, size_t m);
void *model_realloc(void *p, size_t n);

int      theme_model_table_count(void);
unsigned theme_model_mallocs(void);
unsigned theme_model_opens(void);
