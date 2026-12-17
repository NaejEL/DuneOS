#pragma once

#include <stdbool.h>

/*
 * Kernel-internal, not part of the app ABI. True once lwIP is running, which
 * duneos_wifi_init() starts and nothing else does. socket() answers ENETDOWN and
 * getaddrinfo() EAI_FAIL until then, instead of reaching a stack nobody started.
 */
bool duneos_net_stack_up(void);

/* The supervisor, after it deletes `task`: releases the getaddrinfo lists the
 * task never freed. Returns how many. */
int duneos_sock_task_reap(const void *task);
