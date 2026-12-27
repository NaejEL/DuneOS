#pragma once
typedef int esp_log_level_t;
#define ESP_LOG_NONE 0
void esp_log_level_set(const char *tag, esp_log_level_t level);
esp_log_level_t esp_log_level_get(const char *tag);
