#pragma once

/*
 * The interrupt lines of the CPUs, one owner for the image (ll_intr.c): DuneOS's drivers come in by
 * these calls, the ESP-IDF code still in the image by its own names, which the link sends to the same
 * file. The flags and the handle are ESP-IDF's (esp_intr_alloc.h, a header with no driver behind it).
 *
 * A line is taken on the core that asks and its handler runs there. Every other call may come from any
 * core. The comparison build (DUNEOS_HAL_CHIP_BACKEND=idf) keeps ESP-IDF's allocator.
 */

#include "esp_err.h"
#include "esp_intr_alloc.h"

/* Connects `source` to a line and turns it on. ESP_INTR_FLAG_IRAM: the handler, and all it calls, is in
 * internal RAM, and the line stays on while the flash is written; a handler that allocates or frees never
 * takes it (test_ram02_static_ram.py). The handlers of a shared line may run at the same time as this
 * call and as each other's ll_intr_free() on the other core: no lock is held around them. */
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *handle);

/* From a task. The handler does not run any more when this returns. */
esp_err_t ll_intr_free(intr_handle_t handle);

