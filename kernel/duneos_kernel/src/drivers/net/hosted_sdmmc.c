/*
 * The transport of a WiFi companion on an SDMMC slot (net/hosted/hosted.h), on DuneOS's own controller
 * driver (duneos/hal_sdmmc.h).
 */
#include "board_config.h"

#include "duneos/hal_gpio.h"
#include "duneos/hal_sdmmc.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/sdio_card.h"
#include "net/hosted/hal_wifi_hosted.h"

#include <errno.h>

static const char *TAG = "duneos/hosted_sdio";

#define SLOT           DUNEOS_WIFI_HOSTED_SLOT
#define FN             1u
#define REG_MASK       0x3ffu
#define WHOLE(n)       (((n) + HOSTED_BUS_BLOCK - 1) / HOSTED_BUS_BLOCK * HOSTED_BUS_BLOCK)
_Static_assert(HOSTED_BUS_BLOCK == DUNEOS_SDIO_BLOCK, "one block size");

#define RESET_PULSE_MS 10u
#define FIRST_TRY_MS   1500u       /* what esp_hosted leaves the firmware to start */
#define TRY_EACH_MS    100u
#define FN_READY_MS    200u
#define TRY_MS         400u        /* the longest a try lasts: neither the card nor its function gets ready */

static duneos_sdio_card_t s_card;

static int reg_read(void *ctx, uint32_t reg, void *buf, size_t n)
{
    (void)ctx;
    return duneos_sdio_card_move(&s_card, FN, reg & REG_MASK, false, buf, n);
}

static int reg_write(void *ctx, uint32_t reg, const void *buf, size_t n)
{
    (void)ctx;
    uint8_t v = *(const uint8_t *)buf;
    if (n == 1) return duneos_sdio_card_byte(&s_card, FN, reg & REG_MASK, true, &v);
    return duneos_sdio_card_move(&s_card, FN, reg & REG_MASK, true, (void *)(uintptr_t)buf, n);
}

static int data_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    return duneos_sdio_card_move(&s_card, FN, addr, false, buf, WHOLE(n));
}

static int data_write(void *ctx, uint32_t addr, const void *buf, size_t n)
{
    (void)ctx;
    return duneos_sdio_card_move(&s_card, FN, addr, true, (void *)(uintptr_t)buf, WHOLE(n));
}

static void on_interrupt(void *ctx)
{
    (void)ctx;
    hosted_wake();
}

static void arm(void *ctx)
{
    (void)ctx;
    duneos_hal_sdmmc_irq_arm(SLOT);
}

static int slot_up(void)
{
    static const duneos_sdmmc_slot_t cfg = {
        .clk = DUNEOS_WIFI_HOSTED_CLK_PIN, .cmd = DUNEOS_WIFI_HOSTED_CMD_PIN,
#if DUNEOS_WIFI_HOSTED_BUS_WIDTH == 4
        .d = { DUNEOS_WIFI_HOSTED_D0_PIN, DUNEOS_WIFI_HOSTED_D1_PIN, DUNEOS_WIFI_HOSTED_D2_PIN, DUNEOS_WIFI_HOSTED_D3_PIN },
#else
        .d = { DUNEOS_WIFI_HOSTED_D0_PIN, -1, -1, -1 },
#endif
        .lines = DUNEOS_WIFI_HOSTED_BUS_WIDTH,
        .allowed = DUNEOS_SDIO_COMMANDS,
    };
    duneos_hal_sdmmc_close(SLOT);
    return duneos_hal_sdmmc_open(SLOT, &cfg);
}

static int card_up(void)
{
    int rc = duneos_sdio_card_init(&s_card, SLOT, DUNEOS_WIFI_HOSTED_BUS_WIDTH, DUNEOS_WIFI_HOSTED_FREQ_KHZ);
    return rc != 0 ? rc : duneos_sdio_card_enable(&s_card, FN, FN_READY_MS);
}

static int reset(void *ctx)
{
    (void)ctx;
    int rc = slot_up();             /* the lines are driven before the companion starts */

    const int pin = DUNEOS_WIFI_HOSTED_RESET_PIN, on = DUNEOS_WIFI_HOSTED_RESET_ACTIVE_HIGH;
    /* ESP-IDF's driver reserves the pad the first time and warns of a conflict on the next: once */
    static bool dir_set;
    if (!dir_set) dir_set = duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_OUTPUT) == 0;
    (void)duneos_hal_gpio_set_level(pin, on);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, !on);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, on);
    if (rc != 0) {
        klog_e(TAG, "the companion's slot does not open: %d", rc);
        dir_set = false;            /* the line may have been made an input: the next reset asks again */
        return rc;
    }

    /* it answers as a card once its firmware runs */
    uint32_t t0 = osal_uptime_ms();
    osal_delay_ms(FIRST_TRY_MS);
    while ((rc = card_up()) != 0 && osal_uptime_ms() - t0 < HOSTED_RESET_MS - TRY_MS)
        osal_delay_ms(TRY_EACH_MS);
    if (rc != 0) {
        klog_e(TAG, "the companion does not answer as a card: %d", rc);
        dir_set = false;
        return rc;
    }
    duneos_hal_sdmmc_irq(SLOT, on_interrupt, NULL);
    klog_i(TAG, "companion ready in %u ms, %u kHz, %u lines", (unsigned)(osal_uptime_ms() - t0),
           (unsigned)s_card.khz, (unsigned)s_card.lines);
    return 0;
}

const hosted_port_t hosted_port = {
    .bus = { .reg_read = reg_read, .reg_write = reg_write, .data_read = data_read, .data_write = data_write },
    .reset = reset,
    .arm = arm,
};
