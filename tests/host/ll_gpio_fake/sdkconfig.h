#pragma once
/* The chip under test comes from the compiler line: -DFAKE_ESP32, -DFAKE_ESP32S3 or -DFAKE_ESP32P4. */
#if defined(FAKE_ESP32)
#define CONFIG_IDF_TARGET_ESP32 1
#else
#define CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND 1
#if defined(FAKE_ESP32P4)
#define CONFIG_IDF_TARGET_ESP32P4 1
#endif
#endif
