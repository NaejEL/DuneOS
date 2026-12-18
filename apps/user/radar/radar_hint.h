#ifndef RADAR_HINT_H
#define RADAR_HINT_H

#include <stdbool.h>
#include <stdio.h>

/* The control line under the title. Demo is offered only with a sensor: without
 * one the app is already in demo and toggle_demo() refuses to leave it. */
static inline void radar_hint(char *h, size_t n, bool kb, bool sensor,
                              const char *zoom, const char *demo)
{
    if (kb) {
        zoom = "z";
        demo = "d";
    }
    if (!sensor) demo = NULL;
    snprintf(h, n, "%s%s%s%s%s", zoom ? zoom : "", zoom ? " zoom" : "",
             zoom && demo ? "  " : "", demo ? demo : "", demo ? " demo" : "");
}

#endif
