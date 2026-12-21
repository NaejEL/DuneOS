#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "esp_event.h"

ESP_EVENT_DECLARE_BASE(ESP_HOSTED_EVENT);
enum { ESP_HOSTED_EVENT_TRANSPORT_UP = 3 };

typedef struct { uint32_t major1, minor1, patch1; } esp_hosted_coprocessor_fwver_t;

#define ESP_HOSTED_VERSION_MAJOR_1 2
#define ESP_HOSTED_VERSION_MINOR_1 11
#define ESP_HOSTED_VERSION_PATCH_1 7
#define ESP_HOSTED_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))

int esp_hosted_init(void);
int esp_hosted_connect_to_slave(void);
int esp_hosted_get_coprocessor_fwversion(esp_hosted_coprocessor_fwver_t *ver_info);
