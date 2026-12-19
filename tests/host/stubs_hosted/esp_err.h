#pragma once
/* The slice of esp_err.h the hosted WiFi backend names (values as in ESP-IDF). */
typedef int esp_err_t;

#define ESP_OK                    0
#define ESP_FAIL                  (-1)
#define ESP_ERR_NO_MEM            0x101
#define ESP_ERR_INVALID_ARG       0x102
#define ESP_ERR_INVALID_STATE     0x103
#define ESP_ERR_NOT_FOUND         0x105
#define ESP_ERR_NOT_SUPPORTED     0x106
#define ESP_ERR_TIMEOUT           0x107
#define ESP_ERR_WIFI_NOT_INIT     0x3001
#define ESP_ERR_WIFI_NOT_STARTED  0x3002
#define ESP_ERR_WIFI_CONN         0x3003
#define ESP_ERR_WIFI_STATE        0x3005
