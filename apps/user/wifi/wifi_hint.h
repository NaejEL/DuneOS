#ifndef WIFI_HINT_H
#define WIFI_HINT_H

#include "duneos/ui_hint.h"

/* Keyboard hint of the network list. Enter on the highlighted row joins, so
 * the compact form drops it when the full one does not fit. */
static inline void wifi_keys_hint(char *out, size_t cap, int cols, const char *ok,
                                  char scan, char drop, char forget)
{
    char full[64], compact[64];
    snprintf(full, sizeof(full), "%s=join %c=scan %c=drop %c=forget",
             ok, scan, drop, forget);
    snprintf(compact, sizeof(compact), "%c=scan %c=drop %c=forget",
             scan, drop, forget);
    ui_hint_fit(out, cap, cols, full, compact);
}

#endif
