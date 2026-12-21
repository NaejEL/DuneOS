/*
 * arch/xtensa_esp32s3/hal/hal_random.c — ESP-IDF implementation of duneos/hal_random.h
 */
#include "duneos/hal_random.h"

#include "esp_random.h"

void duneos_hal_random_fill(void *buf, size_t len)
{
    esp_fill_random(buf, len);
}
