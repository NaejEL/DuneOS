#pragma once

/*
 * The update protocol of one companion chip, with no device node and no lock around it:
 * what is legal in which state, what is sent to the backend (duneos/hal_companion.h) and
 * under which liveness budget. drv_companion.c puts a /dev node and a mutex on it; the host
 * suite (tests/host/test_companion.c) drives it against a fake backend.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "duneos/companion.h"

/* One liveness section per backend call (BRICK-01), never one per update. The backends bound
 * their own waits (esp_hosted: 5 s per RPC); a budget above that is what turns a wedged
 * backend into a reboot rather than a blocked task. BEGIN and END are the long ones: the chip
 * erases its passive slot at BEGIN and validates then switches image at END. */
#define COMPANION_BUDGET_INFO_MS      10000u
#define COMPANION_BUDGET_BEGIN_MS     30000u
#define COMPANION_BUDGET_WRITE_MS     10000u
#define COMPANION_BUDGET_END_MS       30000u
#define COMPANION_BUDGET_ACTIVATE_MS  10000u
#define COMPANION_BUDGET_RESET_MS      5000u

typedef struct companion_desc {
    const char *id, *chip, *role, *backend, *image, *pinned;
    uint32_t    max_size;
    uint8_t     recovery;
} companion_desc_t;

typedef struct companion_dev {
    const companion_desc_t *desc;
    unsigned                idx;
    uint8_t                 state;
    bool                    updater_open;
    uint32_t                size, written;
    bool                    running_valid;
    companion_version_t     running;
} companion_dev_t;

void    companion_init(companion_dev_t *d, const companion_desc_t *desc, unsigned idx);

/* An open with write access is the one updating opener: 0, or -EBUSY when there is one. */
int     companion_open(companion_dev_t *d, int oflags);
/* Closing the updating opener drops an update left half written. */
void    companion_close(companion_dev_t *d, int oflags);

int     companion_get_info(companion_dev_t *d, companion_info_t *out);
int     companion_begin(companion_dev_t *d, uint32_t size);
/* Bytes taken (at most COMPANION_CHUNK_MAX), or -errno. */
ssize_t companion_write(companion_dev_t *d, const void *buf, size_t len);
int     companion_end(companion_dev_t *d);
int     companion_activate(companion_dev_t *d);
int     companion_abort(companion_dev_t *d);
int     companion_reset(companion_dev_t *d);
