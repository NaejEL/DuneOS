#pragma once

/* Host stand-in for the chip's soc_caps.h: the one capability the transfer engine tests. */
#if defined(FAKE_ESP32)
#define SOC_I2C_STOP_INDEPENDENT 1
#elif !defined(FAKE_S3) && !defined(FAKE_P4)
#error "define FAKE_ESP32, FAKE_S3 or FAKE_P4"
#endif
