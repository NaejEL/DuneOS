/*
 * duneos/hal_random.h — DuneOS Hardware Interface: the platform's random source
 *
 * Pure-C public API.  No ESP-IDF types.
 * Implementation: arch/xtensa_esp32s3/hal/hal_random.c
 *
 * duneos_hal_random_fill() fills a buffer from the hardware generator. On the
 * ESP32 family that generator is a true random source only while the RF
 * subsystem is on or the bootloader's entropy source has run; the callers that
 * need it for a secret (a session token) run with the network up.
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void duneos_hal_random_fill(void *buf, size_t len);

/*
 * duneos_getentropy — the kernel side of getentropy(): at most
 * DUNEOS_GETENTROPY_MAX bytes into a buffer of the calling app. 0, or -1 with
 * errno EINVAL (more than the maximum) or EFAULT (a buffer the app may not write).
 */
#define DUNEOS_GETENTROPY_MAX 256

int duneos_getentropy(void *buf, size_t len);

#ifdef __cplusplus
}
#endif
