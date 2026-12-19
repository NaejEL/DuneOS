#pragma once

/*
 * DuneOS Hardware Interface — companion chip firmware (ADR 076).
 *
 * The seam between drivers/companion/drv_companion.c and the one transport a board reaches its
 * companion over. Pure C: no esp_hosted or SDK type appears here. `idx` is the companion's
 * position in board.yaml `companions:`.
 *
 * Returns: 0 on success, -errno on failure (ADR 001). Every call is bounded by the backend:
 * a companion that does not answer is -ETIMEDOUT, never a blocked task and never an abort.
 * The driver wraps each call in its own liveness section (liveness_guard.h) with a budget
 * that lies above the backend's own bound, so a backend that wedges reboots the board.
 *
 * Implementations:
 *   arch/xtensa_esp32s3/hal/hal_companion_hosted.c — esp_hosted_slave_ota_* over the SDIO link
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The chip's running firmware version. Returns 0 with *valid false when the chip answers no
 * version request (an old slave): "unreadable", not an error. */
int hal_companion_get_version(unsigned idx, bool *valid, uint16_t *major, uint16_t *minor,
                              uint16_t *patch);

/* Start an update of `size` bytes. The chip erases its passive slot: the running image is
 * untouched until END (or ACTIVATE). */
int hal_companion_update_begin(unsigned idx, uint32_t size);

/* One chunk of the image, at most COMPANION_CHUNK_MAX bytes. */
int hal_companion_update_write(unsigned idx, const void *data, size_t len);

/* The image is complete: the chip validates it. A slave older than 2.6.0 then also switches to
 * it and restarts on its own. */
int hal_companion_update_end(unsigned idx);

/* Switch to the written image and restart the chip (a slave from 2.6.0). */
int hal_companion_update_activate(unsigned idx);

/* Forget the update in flight on the host side. No RPC exists to cancel it: the chip's next
 * BEGIN starts over. */
int hal_companion_update_abort(unsigned idx);

/* Pulse the chip's reset line. */
int hal_companion_reset(unsigned idx);

#ifdef __cplusplus
}
#endif
