#pragma once

typedef struct { int level, home, core, moved, done; } place_seen_t;

/* A thread at a place asked for, and one that asks for nothing: what each saw of itself. 0, or an errno. */
int place_run(int prio, int core, place_seen_t *seen);
int place_default(place_seen_t *seen);
