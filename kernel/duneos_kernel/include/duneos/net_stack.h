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

/* The supervisor, when it reaps the slot of pid: stops the soft-AP if that pid
 * started it and drops the pid's hold on the radio, which is given back once no
 * process, open /dev/raw80211 or administratively up interface needs it. Does
 * nothing for a pid that never used WiFi. */
void duneos_wifi_ap_reap(int pid);

/* The radio is given back by a short-lived kernel task, so the call that dropped the last hold
 * returns at once. True while one runs or the driver is being torn down. */
bool duneos_wifi_release_busy(void);

/* /dev/raw80211's open and close: an open descriptor holds the radio. acquire
 * answers -ENODEV when the driver is not up (or going down). */
int  duneos_wifi_raw_acquire(void);
void duneos_wifi_raw_release(void);
