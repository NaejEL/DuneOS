/* test_flash_ask.c — a core that waits for the other one before it uses the flash: whatever the other one does, the
 * wait ends, and no single part of it is long (platform/esp_idf/sched/freertos/flash_ask.h). */
#include <stdbool.h>

#include "tassert.h"

#include "flash_ask.h"

/* Tries until the other core, which needs `needs` microseconds to answer, has stopped. The time spent waiting for it,
 * `*gave_up` when it was given up. */
static uint32_t stop(uint32_t needs, unsigned *tries, uint32_t *longest, bool *gave_up)
{
    uint32_t spent = 0, ask = 0;
    *tries = 0;
    *longest = 0;
    *gave_up = false;
    while ((ask = flash_ask_next(ask, spent)) != 0u) {
        ++*tries;
        *longest = ask > *longest ? ask : *longest;
        if (needs <= ask) {
            return spent + needs;
        }
        spent += ask;
    }
    *gave_up = true;
    return spent;
}

int main(void)
{
    unsigned tries;
    uint32_t longest;
    bool gave_up;

    CHECK(stop(52, &tries, &longest, &gave_up) == 52 && tries == 1 && !gave_up);      /* the chip's worst, measured */
    CHECK(stop(18000, &tries, &longest, &gave_up) < 60000 && tries == 8 && !gave_up); /* the emulator's */
    CHECK(longest == FLASH_ASK_MAX_US);

    const uint32_t spent = stop(UINT32_MAX, &tries, &longest, &gave_up);              /* it never answers */
    CHECK(gave_up && longest == FLASH_ASK_MAX_US && tries < 200);
    CHECK(spent >= FLASH_ASK_TOTAL_US && spent < FLASH_ASK_TOTAL_US + FLASH_ASK_MAX_US);
    return t_report("test_flash_ask");
}
