#pragma once

/*
 * Pin groups (ADR 082): functions of one board port that cannot run together,
 * such as the CardPuter's Grove port, a UART or an I2C bus on the same two pads.
 *
 * A function in a group takes its pins on its first open and gives them back on
 * its last close. An open of another function while the group is held fails with
 * -EBUSY. /dev/logic0 may hold a group as an observer beside an observable
 * (open-drain) function. The group table comes from board_config.h; on a board
 * without groups every call is an inert stub that no driver reaches.
 */

#include <stdbool.h>
#include <stdint.h>

#define PINMUX_PULL_NONE 0
#define PINMUX_PULL_UP   1
#define PINMUX_PULL_DOWN 2

typedef struct {
    const char   *node;          /* the /dev name, for the log */
    uint8_t       group;         /* index into the board's group table */
    bool          observable;    /* an observer may share the group with it */
    uint8_t       npins;
    const int8_t *pins;          /* returned to an input on release */
    int         (*hw_init)(void);
    void        (*hw_deinit)(void);
} pinmux_fn_t;

/* First open of fn: routes the pins by calling hw_init. A further open shares it.
 * 0, or -EBUSY when another function holds the group (one klog_w), or the
 * -errno of a failed hw_init (the group stays free). */
int  pinmux_open(const pinmux_fn_t *fn);

/* Last close: hw_deinit, then every pin of fn back to an input with the group's
 * idle pull. Deferred while a pinmux_enter() section on fn is running. */
void pinmux_close(const pinmux_fn_t *fn);

/* Brackets a call into fn's hardware so a close cannot deinitialise it under
 * the call. pinmux_enter() is false when fn is not held open, or when every
 * call slot of the group stayed taken for a second. The group records the
 * calling task: a call ends when it returns (pinmux_leave, ignored once fn is
 * no longer the holder) or when its task is reaped. */
bool pinmux_enter(const pinmux_fn_t *fn);
void pinmux_leave(const pinmux_fn_t *fn);

/* The supervisor's reap path, right after it deleted `task`: ends every call
 * that task was inside, and, when it died inside hw_init or a release, returns
 * the group to idle. A release that was waiting on those calls runs now.
 * Returns how many calls and half-done operations it ended. */
int  pinmux_task_reap(const void *task);

/* hw_deinit then hw_init on a held fn; the hold and its count are kept. */
int  pinmux_reinit(const pinmux_fn_t *fn);

int  pinmux_group_count(void);

/* Group index of a board pin, or -1 when no group claims it. */
int  pinmux_group_of_pin(int pin);

/* Hold group g as an observer for node `who`: 0, or -EBUSY when an
 * unobservable function holds it (one klog_w). Pair with pinmux_observe_end(),
 * which hands the pins back to the idle pull when the last observer leaves a
 * group nobody else holds. */
int  pinmux_observe_begin(int g, const char *who);
void pinmux_observe_end(int g);
