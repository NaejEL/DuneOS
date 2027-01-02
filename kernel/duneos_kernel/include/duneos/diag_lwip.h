#pragma once
/* Runs `fn` once in lwIP's own task, started if need be, for the conformance build. 0 or -errno. */

int duneos_diag_on_lwip(void (*fn)(void *), void *arg);
