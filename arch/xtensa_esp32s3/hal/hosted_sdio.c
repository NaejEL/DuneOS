/*
 * The transport of a WiFi companion on an SDMMC slot (net/hosted/hosted.h), through ESP-IDF's controller
 * driver and SDIO protocol code, which leave when DuneOS drives the controller itself.
 */
#include "board_config.h"

#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/vfs_errno.h"
#include "net/hosted/hal_wifi_hosted.h"

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "sdmmc_cmd.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/hosted_sdio";

#define CALL(x) duneos_esp_err_to_errno(x)

#define FN            1u
#define BLOCK         HOSTED_BUS_BLOCK
#define REG_MASK      0x3ffu

/* Card registers of function 0. */
#define FN_ENABLE     0x02u
#define FN_READY      0x03u
#define INT_ENABLE    0x04u
#define BLOCK_SIZE_LO(fn) (0x100u * (fn) + 0x10u)

#define RESET_PULSE_MS 10u
#define FIRST_TRY_MS   1500u       /* what esp_hosted leaves the firmware to start */
#define TRY_EACH_MS    100u
#define FN_READY_MS    200u
#define COMMAND_MS     1000

static sdmmc_card_t s_card;
static bool         s_slot;
static void        *s_bounce;       /* for the registers, less than a cache line */
static osal_sem_t   s_armed;
static osal_task_t  s_watch;        /* only while a card is up */

/* ---- transfers ---------------------------------------------------------------------- */

static int reg_read(void *ctx, uint32_t reg, void *buf, size_t n)
{
    (void)ctx;
    return CALL(sdmmc_io_read_bytes(&s_card, FN, reg & REG_MASK, buf, n));
}

static int reg_write(void *ctx, uint32_t reg, const void *buf, size_t n)
{
    (void)ctx;
    if (n == 1) return CALL(sdmmc_io_write_byte(&s_card, FN, reg & REG_MASK, *(const uint8_t *)buf, NULL));
    return CALL(sdmmc_io_write_bytes(&s_card, FN, reg & REG_MASK, buf, n));
}

/* Whole blocks only, which is one command. */
#define WHOLE(n) (((n) + BLOCK - 1) / BLOCK * BLOCK)

static int data_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    return CALL(sdmmc_io_read_blocks(&s_card, FN, addr, buf, WHOLE(n)));
}

static int data_write(void *ctx, uint32_t addr, const void *buf, size_t n)
{
    (void)ctx;
    return CALL(sdmmc_io_write_blocks(&s_card, FN, addr, buf, WHOLE(n)));
}

/* ---- interrupt ------------------------------------------------------------------------ */

/* ESP-IDF's wait for the card's interrupt has a task, which is deleted before the card goes: nothing else
 * ends that wait, and a limit would be an error line of ESP-IDF's each time it is reached. The task holds
 * nothing while it waits. */
static void watch(void *arg)
{
    (void)arg;
    for (;;) {
        (void)osal_sem_take(s_armed, OSAL_WAIT_FOREVER);
        if (sdmmc_io_wait_int(&s_card, osal_ms_to_ticks(OSAL_WAIT_FOREVER)) == ESP_OK) hosted_wake();
    }
}

static void arm(void *ctx)
{
    (void)ctx;
    (void)osal_sem_give(s_armed);
}

static int watch_start(void)
{
    const osal_task_config_t t = {
        .name = "hosted_irq", .func = watch, .stack_size = 2560,
        .priority = (uint8_t)(osal_max_priority() - 3u), .core_id = OSAL_CORE_ANY,
    };
    return osal_task_create(&t, &s_watch);
}

static void watch_stop(void)
{
    if (s_watch) osal_task_delete(s_watch);
    s_watch = NULL;
    (void)osal_sem_take(s_armed, 0);
}

/* ---- reset ------------------------------------------------------------------------------ */

/* Built anew each time: a slot that ran a card does not start another one (sd_slot_sdmmc.c). Releasing it
 * tries to delete the controller too, which the SD card's slot refuses with an error line of no use. */
static int slot_up(void)
{
    if (s_slot) (void)sdmmc_host_deinit_slot(DUNEOS_WIFI_HOSTED_SLOT);
    s_slot = false;
    esp_err_t err = sdmmc_host_init();          /* the SD card's slot may have made it */
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return CALL(err);
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = DUNEOS_WIFI_HOSTED_BUS_WIDTH;
    slot.clk = DUNEOS_WIFI_HOSTED_CLK_PIN;
    slot.cmd = DUNEOS_WIFI_HOSTED_CMD_PIN;
    slot.d0 = DUNEOS_WIFI_HOSTED_D0_PIN;
#if DUNEOS_WIFI_HOSTED_BUS_WIDTH == 4
    slot.d1 = DUNEOS_WIFI_HOSTED_D1_PIN;
    slot.d2 = DUNEOS_WIFI_HOSTED_D2_PIN;
    slot.d3 = DUNEOS_WIFI_HOSTED_D3_PIN;
#endif
    int rc = CALL(sdmmc_host_init_slot(DUNEOS_WIFI_HOSTED_SLOT, &slot));
    s_slot = rc == 0;
    return rc;
}

static int fn0_write(uint32_t reg, uint8_t v)
{
    return CALL(sdmmc_io_write_byte(&s_card, 0, reg, v, NULL));
}

static int function_up(void)
{
    int rc = fn0_write(FN_ENABLE, 1u << FN);
    for (uint32_t t0 = osal_uptime_ms(); rc == 0;) {
        uint8_t ready = 0;
        rc = CALL(sdmmc_io_read_byte(&s_card, 0, FN_READY, &ready));
        if (rc == 0 && ready & 1u << FN) break;
        if (osal_uptime_ms() - t0 > FN_READY_MS) return -ETIMEDOUT;
        osal_delay_ms(1);
    }
    if (rc == 0) rc = fn0_write(INT_ENABLE, 1u | 1u << FN);
    for (uint32_t fn = 0; fn <= FN && rc == 0; fn++) {
        rc = fn0_write(BLOCK_SIZE_LO(fn), (uint8_t)BLOCK);
        if (rc == 0) rc = fn0_write(BLOCK_SIZE_LO(fn) + 1, BLOCK >> 8);
    }
    return rc;
}

static int card_up(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = DUNEOS_WIFI_HOSTED_SLOT;
    host.max_freq_khz = DUNEOS_WIFI_HOSTED_FREQ_KHZ;
    host.command_timeout_ms = COMMAND_MS;
    host.dma_aligned_buffer = s_bounce;
    esp_err_t err = sdmmc_card_init(&host, &s_card);
    return err != ESP_OK ? CALL(err) : function_up();
}

/* What ESP-IDF says of a slot that is released and of a card that is not there yet would read as a fault.
 * The same two as the SD card's slot: a log that keeps its levels in a short table has room for them. */
static const char *const k_quiet[] = { "SD_HOST", "sdmmc_common" };
#define QUIET_N (sizeof k_quiet / sizeof k_quiet[0])

static int reset(void *ctx)
{
    (void)ctx;
    if (!s_armed) s_armed = osal_sem_create_binary();
    if (!s_bounce) s_bounce = osal_mem_aligned_alloc(HOSTED_BUS_ALIGN, BLOCK, OSAL_MEM_DMA);
    if (!s_armed || !s_bounce) return -ENOMEM;
    watch_stop();

    esp_log_level_t level[QUIET_N];
    for (size_t i = 0; i < QUIET_N; i++) {
        level[i] = esp_log_level_get(k_quiet[i]);
        esp_log_level_set(k_quiet[i], ESP_LOG_NONE);
    }
    int rc = slot_up();     /* the lines are driven before the companion starts */

    const int pin = DUNEOS_WIFI_HOSTED_RESET_PIN, on = DUNEOS_WIFI_HOSTED_RESET_ACTIVE_HIGH;
    /* The driver reserves the pad and warns of a conflict the next time: ours leaves its table first. The
     * direction is asked again at each reset: a command may have made the line an input since. */
    (void)duneos_hal_gpio_revoke(pin);
    (void)duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_OUTPUT);
    (void)duneos_hal_gpio_set_level(pin, on);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, !on);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, on);

    /* It answers as a card once its firmware runs. A try against a silent companion costs milliseconds, the
     * controller's own response timeout ending each unanswered command: the budget keeps two waits of margin and
     * counts no length of a try, as hosted_sdmmc.c does where that length is known. */
    uint32_t t0 = osal_uptime_ms();
    osal_delay_ms(FIRST_TRY_MS);
    if (rc == 0) rc = card_up();
    while (rc != 0 && osal_uptime_ms() - t0 < HOSTED_RESET_MS - 2 * TRY_EACH_MS) {
        osal_delay_ms(TRY_EACH_MS);
        rc = slot_up();
        if (rc == 0) rc = card_up();
    }
    for (size_t i = 0; i < QUIET_N; i++) esp_log_level_set(k_quiet[i], level[i]);

    if (rc == 0) rc = watch_start();
    if (rc != 0) klog_e(TAG, "the companion does not answer as a card: %d", rc);
    else klog_i(TAG, "companion ready in %u ms, %d kHz, %d lines", (unsigned)(osal_uptime_ms() - t0),
                s_card.real_freq_khz, 1 << s_card.log_bus_width);
    return rc;
}

const hosted_port_t hosted_port = {
    .bus = { .reg_read = reg_read, .reg_write = reg_write, .data_read = data_read, .data_write = data_write },
    .reset = reset,
    .arm = arm,
};
