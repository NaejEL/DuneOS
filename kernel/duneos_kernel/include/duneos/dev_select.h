#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <sys/select.h>

/*
 * The devfs select registration table (TWDT-01).
 *
 * Pure: no ESP-IDF, so tests/host/test_dev_select.c compiles the shipped
 * source. vfs_dev.c owns the locking and the esp_vfs semaphores; this module
 * owns which task holds which registration, because a task deleted inside
 * select() never reaches esp_vfs_select's epilogue and so never frees its own.
 * The supervisor reaps by owner after every task delete.
 */

#define DEV_SELECT_MAX       4
#define DEV_SELECT_FDS       32    /* DEVFS_MAX_FDS */
#define DEV_SELECT_NAME_MAX  16    /* FreeRTOS task name length */

typedef struct {
    bool        active;
    const void *owner;                          /* the selecting task */
    char        owner_name[DEV_SELECT_NAME_MAX];
    fd_set     *readfds;                        /* live set, ready bits land here */
    fd_set      watch;                          /* read fds this select waits on */
} dev_select_entry_t;

typedef struct {
    dev_select_entry_t e[DEV_SELECT_MAX];
    bool               exhausted;   /* the current exhaustion episode is reported */
} dev_select_table_t;

/*
 * Claims a free entry for `owner`. Returns its index, or -ENOMEM when the table
 * is full. On -ENOMEM, `report` gets the text of the one warning this episode
 * deserves ("no free entry (4/4 held by 'a' 'b' ...)"), or "" when it was
 * already given: an episode lasts until an entry is freed.
 */
int dev_select_claim(dev_select_table_t *t, const void *owner, const char *owner_name,
                     fd_set *readfds, const fd_set *watch,
                     char *report, size_t report_len);

void dev_select_release(dev_select_table_t *t, int idx);

/* Frees every entry `owner` holds; returns how many. A freed entry is never
 * notified again. */
int dev_select_reap(dev_select_table_t *t, const void *owner);

/* Indices of the entries `owner` holds, up to DEV_SELECT_MAX; returns the count. */
int dev_select_owned(const dev_select_table_t *t, const void *owner, int *idx);

/*
 * Sets, in every active entry, the watched fds `match` accepts and stores the
 * index of each entry that gained one in `hits`. Returns how many.
 */
int dev_select_notify(dev_select_table_t *t, bool (*match)(int fd, void *ctx),
                      void *ctx, int *hits);

/* vfs_dev.c, thread context: the kernel side of the above under devfs's lock. */
int  duneos_dev_select_reap_task(const void *task);
void duneos_dev_select_wake_task(const void *task);
