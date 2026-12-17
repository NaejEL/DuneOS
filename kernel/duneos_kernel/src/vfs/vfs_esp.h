#pragma once

#include "duneos/vfs_backend.h"

/* Private to src/vfs/: the esp_vfs passthrough (vfs_esp.c), mounted at "/" by
 * vfs_posix.c, and its variant for the ESP-IDF console devices (mounted below
 * "/dev", which devfs owns). */
extern const duneos_vfs_backend_t duneos_vfs_esp_backend;
extern const duneos_vfs_backend_t duneos_vfs_esp_console_backend;
