#pragma once
#if defined(FAKE_ESP32)
#define CONFIG_IDF_TARGET_ESP32 1
#else
#define CONFIG_IDF_TARGET_ESP32S3 1
#endif
