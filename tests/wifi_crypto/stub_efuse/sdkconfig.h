#pragma once
#if CONFIG_IDF_TARGET_ESP32
#define CONFIG_EFUSE_MAX_BLK_LEN 192  /* the 3/4 coding scheme, the default */
#else
#define CONFIG_EFUSE_MAX_BLK_LEN 256
#endif
