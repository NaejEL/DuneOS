#pragma once

#include "duneos/vfs_backend.h"

/* Private to src/vfs/: the esp_vfs passthrough for the ESP-IDF console devices
 * (vfs_esp.c), mounted by vfs_posix.c below "/dev", which devfs owns. */
extern const duneos_vfs_backend_t duneos_vfs_esp_console_backend;
