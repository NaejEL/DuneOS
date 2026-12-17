#ifndef WIFISCAN_HINT_H
#define WIFISCAN_HINT_H

#include "duneos/ui_hint.h"

static inline void wifiscan_keys_hint(char *out, size_t cap, int cols,
                                      const char *ok, char menu, char sort,
                                      char chan)
{
    char full[64], compact[64];
    snprintf(full, sizeof(full), "%s=info %c=menu %c=sort %c=chan",
             ok, menu, sort, chan);
    snprintf(compact, sizeof(compact), "%c=menu %c=sort %c=chan",
             menu, sort, chan);
    ui_hint_fit(out, cap, cols, full, compact);
}

#endif
