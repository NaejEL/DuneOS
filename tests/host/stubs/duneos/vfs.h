/* Host stand-in for duneos/vfs.h: the real one pulls in esp_err.h and the SD driver. */
#ifndef HOST_STUB_DUNEOS_VFS_H
#define HOST_STUB_DUNEOS_VFS_H

#include <stdbool.h>

typedef int esp_err_t;
#define ESP_OK            0
#define ESP_ERR_NO_MEM    0x101

static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "err"; }

esp_err_t duneos_vfs_mount_tmp(void);

#endif
