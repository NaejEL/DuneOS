/*
 * The SD slot on an SDMMC controller, through ESP-IDF's driver and protocol code, which this file
 * alone still calls. sd_slot_native.c takes its place, in the builds that ask for DuneOS's own
 * driver until it has run on the board.
 */
#include "board_config.h"

#if defined(DUNEOS_SD_SDMMC) && DUNEOS_SD_SDMMC
#ifndef SDSLOT_NATIVE

#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/osal.h"
#include "duneos/sd_ioctl.h"
#include "duneos/sd_lostwrite.h"
#include "duneos/sd_slot.h"
#include "duneos/vfs.h"
#include "duneos/vfs_errno.h"

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "sd_protocol_defs.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/sd";

#define POWER_UP_MS 10u

typedef struct {
    duneos_sd_medium_t m;        /* first: what the callers hold */
    sdmmc_card_t       card;
} slot_card_t;

/* ---- commands ------------------------------------------------------------ */

/* sdmmc_read_sectors follows every read with a status command and uses the answer only to explain
 * a read that failed. After one that succeeded it is a whole transaction whose answer is dropped,
 * so it is answered here, for the task that just read, and never reaches the card. */
static volatile osal_task_t s_after_read_ok;
static uint8_t              s_write_protect;

static bool is_write(const sdmmc_command_t *cmd)
{
    return cmd->opcode == MMC_WRITE_BLOCK_SINGLE || cmd->opcode == MMC_WRITE_BLOCK_MULTIPLE;
}

/* Installed as the host's do_transaction, which the card copies at init: every command is one
 * bounded section, never a whole action. */
static esp_err_t transaction_inner(int slot, sdmmc_command_t *cmd)
{
    if (cmd->opcode == MMC_SEND_STATUS && s_after_read_ok == osal_task_current()) {
        s_after_read_ok = NULL;
        cmd->response[0] = 0;
        return ESP_OK;
    }
    int entered = duneos_vfs_sd_enter();
    if (entered < 0) return entered == -EBUSY ? ESP_ERR_INVALID_STATE : ESP_ERR_TIMEOUT;

    int live = duneos_liveness_guard_enter("sd/xfer", DUNEOS_LIVENESS_SD_XFER_MS);
    esp_err_t err = sdmmc_host_do_transaction(slot, cmd);
    duneos_liveness_guard_leave(live);
    esp_err_t res = sdlw_result(err, cmd->error);
    if (is_write(cmd) && res != ESP_OK)
        duneos_vfs_sd_write_failed(cmd->opcode, duneos_esp_err_to_errno(res), 0, cmd->arg);
    if (cmd->opcode == MMC_SEND_CSD)
        s_write_protect = res == ESP_OK ? sdctl_csd_wp_flags_native(cmd->response[0]) : 0;
    s_after_read_ok = res == ESP_OK && (cmd->opcode == MMC_READ_BLOCK_SINGLE ||
                                        cmd->opcode == MMC_READ_BLOCK_MULTIPLE)
                          ? osal_task_current() : NULL;
    duneos_vfs_sd_leave(entered);
    return err;
}

/* A failed CMD25 must not be acknowledged (sd_lostwrite.h): ESP-IDF 6.1.1 reuses its error for the
 * ACMD22 that follows, so a card that answers that one makes the write look done. The memo is per
 * task; the table is touched under a spinlock, never across a bus access. */
static sdlw_t           s_lostwrite;
static osal_spinlock_t  s_lostwrite_mux = OSAL_SPINLOCK_INIT;

static esp_err_t transaction_guarded(int slot, sdmmc_command_t *cmd)
{
    const void *task = osal_task_current();
    osal_critical_enter(&s_lostwrite_mux);
    int refused = sdlw_before(&s_lostwrite, task, (uint8_t)cmd->opcode);
    osal_critical_exit(&s_lostwrite_mux);
    if (refused) return (esp_err_t)refused;

    esp_err_t err = transaction_inner(slot, cmd);

    osal_critical_enter(&s_lostwrite_mux);
    sdlw_after(&s_lostwrite, task, (uint8_t)cmd->opcode, sdlw_result((int)err, (int)cmd->error));
    osal_critical_exit(&s_lostwrite_mux);
    return err;
}

/* ---- controller ---------------------------------------------------------- */

static bool                 s_up;
static bool                 s_slot_used;
static bool                 s_empty;
static sd_pwr_ctrl_handle_t s_pwr;

/* The LDO is created once and kept (ADR 055 addendum): the card's VDD is the on-chip LDO channel
 * itself. An eject releases nothing but the card; the slot goes at the next bring-up, and the
 * driver then deletes the controller unless the WiFi companion's slot holds it. So the controller
 * is not remembered here: ESP-IDF 6.1 answers a second sdmmc_host_init() with the one it holds, or
 * makes a new one. Only the slot is tracked, through s_up. */
static esp_err_t host_ensure(void)
{
    if (s_up) return ESP_OK;

    esp_err_t err;
#ifdef DUNEOS_SD_LDO_CHAN
    if (!s_pwr) {
        sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = DUNEOS_SD_LDO_CHAN };
        err = sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr);
        if (err != ESP_OK) {
            klog_e(TAG, "SD LDO channel %d failed: %s", DUNEOS_SD_LDO_CHAN, esp_err_to_name(err));
            return err;
        }
        /* The card is not powered before the channel is: let VDD settle. */
        osal_delay_ms(POWER_UP_MS);
    }
#endif

    err = sdmmc_host_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "SDMMC host init failed: %s", esp_err_to_name(err));
        return err;
    }

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = DUNEOS_SD_BUS_WIDTH;
    slot.clk = DUNEOS_SD_CLK_PIN;
    slot.cmd = DUNEOS_SD_CMD_PIN;
    slot.d0 = DUNEOS_SD_D0_PIN;
#if DUNEOS_SD_BUS_WIDTH == 4
    slot.d1 = DUNEOS_SD_D1_PIN;
    slot.d2 = DUNEOS_SD_D2_PIN;
    slot.d3 = DUNEOS_SD_D3_PIN;
#endif
#if DUNEOS_SD_CD_PIN >= 0
    slot.cd = DUNEOS_SD_CD_PIN;
#endif
    err = sdmmc_host_init_slot(DUNEOS_SD_SDMMC_SLOT, &slot);
    if (err != ESP_OK) {
        klog_e(TAG, "SDMMC slot init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_up = true;
    return ESP_OK;
}

int duneos_sd_slot_bus_up(void)
{
    return duneos_esp_err_to_errno(host_ensure());
}

/* The host and the LDO are never released. */
void duneos_sd_slot_bus_down(void) {}

/* ---- the medium ---------------------------------------------------------- */

static sdmmc_card_t *card_of(duneos_sd_medium_t *m)
{
    return &((slot_card_t *)m)->card;
}

static int medium_read(duneos_sd_medium_t *m, void *buf, uint64_t lba, uint32_t count)
{
    return duneos_esp_err_to_errno(sdmmc_read_sectors(card_of(m), buf, (size_t)lba, count));
}

static int medium_write(duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count)
{
#ifdef SDSLOT_READ_ONLY
    (void)m; (void)buf; (void)lba; (void)count;
    return -EROFS;
#else
    return duneos_esp_err_to_errno(sdmmc_write_sectors(card_of(m), buf, (size_t)lba, count));
#endif
}

static int medium_status(duneos_sd_medium_t *m)
{
    return duneos_esp_err_to_errno(sdmmc_get_status(card_of(m)));
}

int duneos_sd_slot_open(bool powered_now, duneos_sd_medium_t **out)
{
    (void)powered_now;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_1BIT | SDMMC_HOST_FLAG_DEINIT_ARG;
#if DUNEOS_SD_BUS_WIDTH == 4
    host.flags |= SDMMC_HOST_FLAG_4BIT;
#endif
    host.slot = DUNEOS_SD_SDMMC_SLOT;
    host.pwr_ctrl_handle = s_pwr;
    host.max_freq_khz = DUNEOS_SD_FREQ_KHZ;
    host.do_transaction = transaction_guarded;
    host.command_timeout_ms = DUNEOS_SD_CMD_TIMEOUT_MS;

    slot_card_t *s = calloc(1, sizeof *s);
    if (!s) return -ENOMEM;

    esp_err_t err;
    /* A slot that ran a card is rebuilt, not reset: set_card_clk on it before the first transaction
     * asserts in the driver, and after it the data path stays wedged (send_scr 0xffffffff, then
     * idle-state timeouts) whatever width and clock are put back. The LDO stays up.
     * ESP-IDF's slot release also tries to delete the controller, which a second registered slot
     * (the WiFi companion) refuses with an error line; it maps that refusal to ESP_OK itself, so
     * the line is noise. */
    esp_log_level_t host_level = esp_log_level_get("SD_HOST");
    esp_log_level_set("SD_HOST", ESP_LOG_NONE);
    if (s_slot_used) {
        err = sdmmc_host_deinit_slot(DUNEOS_SD_SDMMC_SLOT);
        if (err != ESP_OK)
            klog_w(TAG, "SDMMC slot release failed: %s", esp_err_to_name(err));
        s_up = false;
    }
    esp_log_level_set("SD_HOST", host_level);
    err = host_ensure();
    if (err != ESP_OK) {
        free(s);
        return duneos_esp_err_to_errno(err);
    }

    /* A board with no card-detect line learns "no card" from CMD0/CMD8 timing out; the driver logs
     * that as three errors, which reads as a fault at every boot. */
    esp_log_level_t common_level = esp_log_level_get("sdmmc_common");
    esp_log_level_set("sdmmc_common", ESP_LOG_NONE);
    err = sdmmc_card_init(&host, &s->card);
    esp_log_level_set("sdmmc_common", common_level);
    s_slot_used = true;
    s_empty = (err == ESP_ERR_TIMEOUT);
    if (err != ESP_OK) {
        if (!s_empty) klog_e(TAG, "sdmmc_card_init failed: %s", esp_err_to_name(err));
        free(s);
        return duneos_esp_err_to_errno(err);
    }

    duneos_sd_medium_t *m = &s->m;
    m->sectors       = (uint64_t)s->card.csd.capacity;
    m->sector_size   = (uint32_t)s->card.csd.sector_size;
    m->khz           = (uint32_t)s->card.real_freq_khz;
    m->lines         = (uint8_t)(1u << s->card.log_bus_width);
    m->write_protect = s_write_protect;
    memcpy(m->name, s->card.cid.name, sizeof m->name - 1);
    m->read   = medium_read;
    m->write  = medium_write;
    m->status = medium_status;
#ifdef SDSLOT_READ_ONLY
    m->read_only = true;
#endif
    *out = m;
    return 0;
}

void duneos_sd_slot_close(duneos_sd_medium_t *m)
{
    free(m);
}

bool duneos_sd_slot_empty(void)
{
    return s_empty;
}

#endif
#endif
