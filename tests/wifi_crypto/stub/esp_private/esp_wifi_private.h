#pragma once
/* The adapter members that os.h's inline functions name; nothing under test calls them. */
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    void (*_timer_setfn)(void *, void *, void *);
    void (*_timer_disarm)(void *);
    void (*_timer_arm)(void *, uint32_t, bool);
    void (*_timer_arm_us)(void *, uint32_t, bool);
    void (*_timer_done)(void *);
} wifi_osi_funcs_t;
#define OSI_FUNCS_TIME_BLOCKING 0xffffffffu
