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
#define BLOCK         512u
#define REG_MASK      0x3ffu
#define BLOCKS_MAX    (HOSTED_READ_CHUNK / BLOCK)

/* Card registers of function 0. */
#define FN_ENABLE     0x02u
#define FN_READY      0x03u
#define INT_ENABLE    0x04u
#define BLOCK_SIZE_LO(fn) (0x100u * (fn) + 0x10u)

#define RESET_PULSE_MS 10u
#define FIRST_TRY_MS   1500u       /* what esp_hosted leaves the firmware to start */
#define TRY_EACH_MS    100u
#define FN_READY_MS    200u
#define WAIT_SLICE_MS  100u
#define COMMAND_MS     1000

static sdmmc_card_t s_card;
static bool         s_slot, s_card_up;
static void        *s_bounce;       /* for the end of a transfer, less than a cache line or a word */
static osal_sem_t   s_armed;
static osal_mutex_t s_watching;     /* held while the interrupt line is watched */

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

/* Whole blocks first, then the rest byte by byte: the last one must land at the end of the window. */
static int data_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    size_t blocks = n / BLOCK * BLOCK;
    int    rc = blocks ? CALL(sdmmc_io_read_blocks(&s_card, FN, addr, buf, blocks)) : 0;
    if (rc == 0 && n > blocks)
        rc = CALL(sdmmc_io_read_bytes(&s_card, FN, addr + blocks, (uint8_t *)buf + blocks, n - blocks));
    return rc;
}

static int data_write(void *ctx, uint32_t addr, const void *buf, size_t n)
{
    (void)ctx;
    size_t blocks = n / BLOCK * BLOCK;
    int    rc = blocks ? CALL(sdmmc_io_write_blocks(&s_card, FN, addr, buf, blocks)) : 0;
    if (rc == 0 && n > blocks)
        rc = CALL(sdmmc_io_write_bytes(&s_card, FN, addr + blocks, (const uint8_t *)buf + blocks, n - blocks));
    return rc;
}

/* ---- interrupt ------------------------------------------------------------------------ */

/* ESP-IDF's wait for the card's interrupt cannot be woken by anything else, so it has a task. */
static void watch(void *arg)
{
    (void)arg;
    for (;;) {
        (void)osal_sem_take(s_armed, OSAL_WAIT_FOREVER);
        osal_mutex_lock(s_watching);
        esp_err_t err = s_card_up ? sdmmc_io_wait_int(&s_card, osal_ms_to_ticks(WAIT_SLICE_MS)) : ESP_FAIL;
        osal_mutex_unlock(s_watching);
        if (err == ESP_OK)              hosted_wake();
        else if (err == ESP_ERR_TIMEOUT) (void)osal_sem_give(s_armed);
    }
}

static void arm(void *ctx)
{
    (void)ctx;
    (void)osal_sem_give(s_armed);
}

static int start_once(void)
{
    static osal_task_t task;
    if (!s_armed) s_armed = osal_sem_create_binary();
    if (!s_watching) s_watching = osal_mutex_create();
    if (!s_bounce) s_bounce = osal_mem_aligned_alloc(HOSTED_BUS_ALIGN, BLOCK, OSAL_MEM_DMA);
    if (!s_armed || !s_watching || !s_bounce) return -ENOMEM;
    if (!task) {
        const osal_task_config_t t = {
            .name = "hosted_irq", .func = watch, .stack_size = 2560,
            .priority = (uint8_t)(osal_max_priority() - 3u), .core_id = OSAL_CORE_ANY,
        };
        int rc = osal_task_create(&t, &task);
        if (rc != 0) return rc;
    }
    return 0;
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

/* What ESP-IDF says of a card that is not there yet would read as a fault at every start. */
static const char *const k_quiet[] = { "SD_HOST", "SD_TRANS", "sdmmc_init", "sdmmc_common", "sdmmc_io", "sdmmc_sd" };
#define QUIET_N (sizeof k_quiet / sizeof k_quiet[0])

static int reset(void *ctx)
{
    (void)ctx;
    int rc = start_once();
    if (rc != 0) return rc;
    osal_mutex_lock(s_watching);
    s_card_up = false;
    rc = slot_up();         /* the lines are driven before the companion starts */

    const int pin = DUNEOS_WIFI_HOSTED_RESET_PIN, on = DUNEOS_WIFI_HOSTED_RESET_ACTIVE_HIGH;
    (void)duneos_hal_gpio_set_level(pin, on);
    (void)duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_OUTPUT);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, !on);
    osal_delay_ms(RESET_PULSE_MS);
    (void)duneos_hal_gpio_set_level(pin, on);

    /* it answers as a card once its firmware runs */
    esp_log_level_t level[QUIET_N];
    for (size_t i = 0; i < QUIET_N; i++) {
        level[i] = esp_log_level_get(k_quiet[i]);
        esp_log_level_set(k_quiet[i], ESP_LOG_NONE);
    }
    uint32_t t0 = osal_uptime_ms();
    osal_delay_ms(FIRST_TRY_MS);
    if (rc == 0) rc = card_up();
    while (rc != 0 && osal_uptime_ms() - t0 < HOSTED_RESET_MS - 2 * TRY_EACH_MS) {
        osal_delay_ms(TRY_EACH_MS);
        rc = slot_up();
        if (rc == 0) rc = card_up();
    }
    for (size_t i = 0; i < QUIET_N; i++) esp_log_level_set(k_quiet[i], level[i]);

    s_card_up = rc == 0;
    osal_mutex_unlock(s_watching);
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
