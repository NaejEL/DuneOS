/*
 * duneos/hal_companion.h for a companion with Espressif's esp_hosted firmware, over the link its WiFi uses.
 *
 * What the firmware does with the requests, read in its sources (firmware/esp_hosted_slave_c6/README.md):
 * before 2.6.0, END validates the image, makes it the one that boots and restarts the chip 5 s later, and
 * there is no request to switch; from 2.6.0, END only validates. No version has a request to give an
 * update up: the next BEGIN starts over. Some report a failed write as done, so the caller believes the
 * version the chip gives after its restart, not these results.
 */
#include "board_config.h"
#include "hal_wifi_hosted.h"
#include "duneos/hal_companion.h"
#include "duneos/klog.h"

#include <errno.h>

static const char *TAG = "duneos/hal_companion_hosted";

/* Under the budgets of companion_core.h, less the time of a link to bring up. */
#define VERSION_MS 2000u
#define BEGIN_MS   24000u       /* it erases a whole slot of its flash */
#define WRITE_MS   5000u
#define END_MS     24000u
#define SWITCH_MS  5000u

static int ready(unsigned idx)
{
    return idx < DUNEOS_COMPANION_COUNT ? hal_wifi_hosted_link_up(HOSTED_IF_DOWN) : -ENODEV;
}

static int ask(hosted_call_t what, uint32_t ms)
{
    return hosted_call(&(hosted_request_t){ .call = (uint16_t)what }, NULL, NULL, ms);
}

static void take_version(void *ctx, const hosted_msg_t *m)
{
    uint16_t *v = ctx;
    for (unsigned i = 0; i < 3; i++) v[i] = (uint16_t)hosted_reply_int(m, 2 + i);
}

int hal_companion_get_version(unsigned idx, bool *valid, uint16_t *major, uint16_t *minor, uint16_t *patch)
{
    int rc = ready(idx);
    if (rc != 0) return rc;
    uint16_t v[3] = { 0 };
    rc = hosted_call(&(hosted_request_t){ .call = HOSTED_VERSION }, take_version, v, VERSION_MS);
    *valid = rc == 0;
    if (rc != 0) klog_w(TAG, "the companion answers no version request");
    *major = v[0];
    *minor = v[1];
    *patch = v[2];
    return 0;
}

int hal_companion_update_begin(unsigned idx, uint32_t size)
{
    (void)size;
    int rc = ready(idx);
    if (rc == 0) rc = hosted_update(true);
    if (rc == 0) rc = ask(HOSTED_UPDATE_BEGIN, BEGIN_MS);
    if (rc != 0) (void)hosted_update(false);
    return rc;
}

/* From here on the link is never brought up again: a companion that restarted has forgotten the update. */
int hal_companion_update_write(unsigned idx, const void *data, size_t len)
{
    if (idx >= DUNEOS_COMPANION_COUNT) return -ENODEV;
    const hosted_blob_t b = { .data = data, .len = len };
    return hosted_call(&(hosted_request_t){ .call = HOSTED_UPDATE_WRITE, .body = hosted_body_update, .arg = &b },
                       NULL, NULL, WRITE_MS);
}

int hal_companion_update_end(unsigned idx)
{
    return idx < DUNEOS_COMPANION_COUNT ? ask(HOSTED_UPDATE_END, END_MS) : -ENODEV;
}

int hal_companion_update_activate(unsigned idx)
{
    return idx < DUNEOS_COMPANION_COUNT ? ask(HOSTED_UPDATE_SWITCH, SWITCH_MS) : -ENODEV;
}

int hal_companion_update_abort(unsigned idx)
{
    return idx < DUNEOS_COMPANION_COUNT ? hosted_update(false) : -ENODEV;
}

/* The WiFi's setup goes with it: the next connection sets it up again. */
int hal_companion_reset(unsigned idx)
{
    if (idx >= DUNEOS_COMPANION_COUNT) return -ENODEV;
    (void)hosted_update(false);
    return hal_wifi_hosted_link_up(HOSTED_NOW);
}
