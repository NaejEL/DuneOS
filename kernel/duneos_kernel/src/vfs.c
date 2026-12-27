// First: a board with GPIO expanders defines DUNEOS_GPIO_DIR_INPUT as a macro, which breaks the enum.
#include "duneos/hal_gpio.h"
#include "duneos/vfs.h"
#include "duneos/vfs_errno.h"
#include "duneos/klog.h"
#include "duneos/hal_usb.h"
#include "duneos/liveness_guard.h"
#include "duneos/msc_guard.h"
#include "duneos/sd_admin.h"
#include "duneos/sd_ioctl.h"
#include "duneos/sd_wake.h"
#include "duneos/sd_lostwrite.h"

#include "duneos/hal_flash.h"
#include "duneos/osal.h"
#include "duneos/vfs_lfs.h"
#include "duneos/vfs_posix.h"
#include "board_config.h"

#ifndef DUNEOS_SD_SDMMC
#define DUNEOS_SD_SDMMC 0
#endif

#ifdef ESP_PLATFORM
#include "duneos/vfs_fat.h"
#include "driver/spi_master.h"
#if DUNEOS_SD_SDMMC
#include "driver/sdmmc_host.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#else
#include "driver/sdspi_host.h"
#endif
#include "sdmmc_cmd.h"
#include "sd_protocol_defs.h"
#include "esp_log.h"
#include "esp_system.h"
#endif

#include "board_info.h"

#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdbool.h>

/* DUNEOS_HAS_SD defaults to 1 (SD present) if not set by bspgen */
#ifndef DUNEOS_HAS_SD
#define DUNEOS_HAS_SD 1
#endif

static const char *TAG = "duneos/vfs";

/* LittleFS is the root filesystem ("/"); the sub-mounts (/data, /sd, /tmp, /dev)
 * still win via longest-prefix matching. FLASH_MOUNT_POINT is the prefix used for
 * path building (so FLASH_MOUNT_POINT "/bin" == "/bin"); FLASH_MOUNT_NAME is the
 * mount-table path and the registry/log name. */
#define FLASH_MOUNT_POINT   ""
#define FLASH_MOUNT_NAME    "/"
#define FLASH_PARTITION     "sysbin"
#define DATA_MOUNT_POINT    "/data"
#define DATA_PARTITION      "userdata"
#define SD_MOUNT_POINT      "/sd"

static sdmmc_card_t *s_card          = NULL;
static duneos_lfs_t *s_root_fs       = NULL;
static duneos_lfs_t *s_data_fs       = NULL;
static bool          s_initialized   = false;
static bool          s_flash_mounted = false;
static bool          s_data_mounted  = false;
static bool          s_sd_mounted    = false;

/* -------------------------------------------------------------------------
 * Mount registry — tracks all active VFS mount points for ls /
 * ---------------------------------------------------------------------- */

#define MOUNT_REGISTRY_MAX 8
#define MOUNT_PATH_MAX     32

static char s_mount_paths[MOUNT_REGISTRY_MAX][MOUNT_PATH_MAX];
static int  s_mount_count = 0;

static void register_mount(const char *path)
{
    for (int i = 0; i < s_mount_count; i++)
        if (strcmp(s_mount_paths[i], path) == 0) return;
    if (s_mount_count >= MOUNT_REGISTRY_MAX) return;
    strncpy(s_mount_paths[s_mount_count], path, MOUNT_PATH_MAX - 1);
    s_mount_paths[s_mount_count][MOUNT_PATH_MAX - 1] = '\0';
    s_mount_count++;
}

#if DUNEOS_HAS_SD
static void unregister_mount(const char *path)
{
    for (int i = 0; i < s_mount_count; i++) {
        if (strcmp(s_mount_paths[i], path) != 0) continue;
        for (int j = i; j < s_mount_count - 1; j++)
            memcpy(s_mount_paths[j], s_mount_paths[j + 1], MOUNT_PATH_MAX);
        s_mount_count--;
        return;
    }
}
#endif

int duneos_vfs_list_mounts(char (*out)[32], int max)
{
    int n = s_mount_count < max ? s_mount_count : max;
    _Static_assert(sizeof(out[0]) == MOUNT_PATH_MAX, "a whole path, its end included");
    for (int i = 0; i < n; i++) memcpy(out[i], s_mount_paths[i], MOUNT_PATH_MAX);
    return n;
}

static bool path_under(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/* Total + free bytes of the filesystem backing `path` (for `df`). 0 on success,
 * -errno otherwise. /tmp, /dev, /proc and /sys have no block accounting (-ENODEV). */
int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    if (!path || !total || !freeb) return -EINVAL;

    /* /sd (FAT) and the overlay mounts are matched first; everything else —
     * "/", "/bin", "/etc"… — is backed by the root LittleFS. */
    if (strncmp(path, DATA_MOUNT_POINT, sizeof(DATA_MOUNT_POINT) - 1) == 0) {
        uint64_t t = 0, u = 0;
        if (!s_data_mounted) return -ENODEV;
        if (duneos_lfs_info(s_data_fs, &t, &u) != 0) return -EIO;
        *total = t;
        *freeb = t - u;
        return 0;
    }
#if DUNEOS_HAS_SD
    if (strncmp(path, SD_MOUNT_POINT, sizeof(SD_MOUNT_POINT) - 1) == 0) {
        uint64_t t = 0, f = 0;
        if (duneos_vfs_sd_space(&t, &f) != 0) return -EIO;
        *total = t;
        *freeb = f;
        return 0;
    }
#endif
    if (strncmp(path, "/tmp", 4) == 0 || strncmp(path, "/dev", 4) == 0 || path_under(path, "/run") ||
        path_under(path, "/proc") || path_under(path, "/sys"))
        return -ENODEV;

    uint64_t t = 0, u = 0;
    if (!s_flash_mounted || duneos_lfs_info(s_root_fs, &t, &u) != 0) return -EIO;
    *total = t;
    *freeb = t - u;
    return 0;
}

/* -------------------------------------------------------------------------
 * Public availability queries
 * ---------------------------------------------------------------------- */

bool          duneos_vfs_flash_available(void) { return s_flash_mounted; }
bool          duneos_vfs_data_available(void)  { return s_data_mounted;  }
bool          duneos_vfs_sd_available(void)    { return s_sd_mounted;    }
sdmmc_card_t *duneos_vfs_get_sd_card(void)     { return s_card;          }

/* -------------------------------------------------------------------------
 * Flash (LittleFS)
 * ---------------------------------------------------------------------- */

/* The partition becomes the LittleFS medium. -ENXIO: the table has no such entry;
 * any other -errno is the mount's. An unreadable filesystem is formatted. */
static int mount_partition(const char *label, duneos_lfs_t **fs)
{
    duneos_hal_flash_t *flash = NULL;
    int rc = duneos_hal_flash_open(label, &flash);
    if (rc != 0) return rc == -ENOENT ? -ENXIO : rc;

    return duneos_lfs_mount(flash, true, fs);
}

int duneos_vfs_mount_flash(void)
{
    int rc = mount_partition(FLASH_PARTITION, &s_root_fs);
    if (rc == 0) rc = duneos_vfs_mount_native(FLASH_MOUNT_NAME, &duneos_lfs_backend, s_root_fs);
    if (rc != 0) {
        /* -ENXIO is the partition table having no such entry, which says
         * nothing about the contents of the flash. Reporting that as corruption
         * sends the reader looking for a bad image instead of a bad table. A
         * genuinely unreadable filesystem fails the mount, and the mount
         * reformats it before it gives up. */
        if (rc == -ENXIO) {
            klog_e(TAG, "no '" FLASH_PARTITION "' partition in the partition "
                        "table — the entry is missing or could not be mapped");
            return -ENODEV;
        }
        klog_e(TAG, "'" FLASH_PARTITION "' found but LittleFS mount "
                    "failed: %d", rc);
        return -EIO;
    }

    s_flash_mounted = true;
    register_mount(FLASH_MOUNT_NAME);
    klog_i(TAG, "LittleFS mounted at " FLASH_MOUNT_NAME " (root)");
    return 0;
}

/* -------------------------------------------------------------------------
 * User data (LittleFS) — app-writable state that survives a reflash
 *
 * `dbt system flash` regenerates the whole flash-root image, so anything an app
 * writes there (wifi known.yaml, scores, prefs) dies on every firmware
 * update. /data lives on its own `userdata` partition that no flashing flow
 * touches. Formatted on first mount (the partition ships as raw/FAT space
 * on tables generated before 2026-07); absent partition = old table, non-
 * fatal, apps fall back to the flash root.
 * ---------------------------------------------------------------------- */

static int duneos_vfs_mount_data(void)
{
    int rc = mount_partition(DATA_PARTITION, &s_data_fs);
    if (rc == -ENXIO) {
        klog_w(TAG, "no '" DATA_PARTITION "' partition — /data unavailable "
                    "(re-run bspgen + reflash kernel to get one)");
        return rc;
    }
    if (rc == 0) rc = duneos_vfs_mount_native(DATA_MOUNT_POINT, &duneos_lfs_backend, s_data_fs);
    if (rc != 0) {
        klog_e(TAG, "/data mount failed: %d", rc);
        return rc;
    }

    s_data_mounted = true;
    register_mount(DATA_MOUNT_POINT);
    klog_i(TAG, "LittleFS mounted at " DATA_MOUNT_POINT);
    return 0;
}

/* -------------------------------------------------------------------------
 * First-boot provisioning
 * ---------------------------------------------------------------------- */

int duneos_vfs_provision_flash(void)
{
    if (g_duneos_blob_count == 0) return 0;

    /* Ensure /bin exists */
    struct stat st;
    if (stat(FLASH_MOUNT_POINT "/bin", &st) != 0) {
        if (mkdir(FLASH_MOUNT_POINT "/bin", 0755) != 0 && errno != EEXIST) {
            int e = errno;
            klog_w(TAG, "cannot create /bin: %d", e);
            return -e;
        }
    }

    for (int i = 0; i < g_duneos_blob_count; i++) {
        char path[64];
        snprintf(path, sizeof(path), FLASH_MOUNT_POINT "/bin/%s",
                 g_duneos_blobs[i].name);

        if (stat(path, &st) == 0) continue;  /* already provisioned */

        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            klog_w(TAG, "cannot create %s: %d", path, errno);
            continue;
        }
        ssize_t written = write(fd, g_duneos_blobs[i].data,
                                g_duneos_blobs[i].size);
        close(fd);

        if (written != (ssize_t)g_duneos_blobs[i].size) {
            klog_w(TAG, "partial write to %s", path);
        } else {
            klog_i(TAG, "provisioned %s (%u B)", path,
                   (unsigned)g_duneos_blobs[i].size);
        }
    }

    return 0;
}

/* -------------------------------------------------------------------------
 * SD card (FatFS over SPI)
 * ---------------------------------------------------------------------- */

#if DUNEOS_HAS_SD
/* USB-04: one lock for the SD card's command stream. The MSC task holds it for a
 * whole sector transfer (every command of it), device-side tasks per command, so
 * a host sector is never split by a device command. The SPI2 bus itself, shared
 * with the display and the CC1101, is arbitrated per transaction by ESP-IDF's
 * bus lock underneath; every tenant polls, none uses the bus interrupt
 * (docs/dev/usb-msc-shared-spi.md). */
static duneos_fat_t        *s_fat;
static osal_sem_t           s_sd_bus;
static volatile osal_task_t s_sd_bus_owner;
#define DUNEOS_SD_QUIESCE_MS 300u
static bool               (*s_host_owns_medium)(void);
static bool                 s_host_busy_logged;

int duneos_vfs_sd_bus_lock(uint32_t timeout_ms)
{
    if (!s_sd_bus) return -ENODEV;
    int r = osal_sem_take(s_sd_bus, timeout_ms);
    if (r != 0) return -ETIMEDOUT;
    s_sd_bus_owner = osal_task_current();
    return 0;
}

void duneos_vfs_sd_bus_unlock(void)
{
    s_sd_bus_owner = NULL;
    osal_sem_give(s_sd_bus);
}

void duneos_vfs_sd_set_host_probe(bool (*host_owns_medium)(void))
{
    s_host_owns_medium = host_owns_medium;
}

static bool host_owns_medium_now(void)
{
    return s_host_owns_medium && s_host_owns_medium();
}

/* sdmmc_read_sectors follows every read with a status command and uses the answer
 * only to explain a read that failed. After a read that succeeded it is a whole
 * transaction (0.5 ms against about 2 ms for the read) whose answer is dropped, so
 * it is answered here, for the task that just read, and never reaches the card.
 * Skipping it loses nothing: in SPI mode a read error comes back in the command's
 * R1 (sdspi_transaction.c, r1_response_to_err) or as a data error token or CRC
 * mismatch (sdspi_host.c, start_command_read_blocks); each leaves err non-zero, and
 * the shortcut is armed only for a read whose err is zero. */
static volatile osal_task_t s_after_read_ok;

/* What `sd info` says about the card's health. On a `console: uart` board
 * ESP-IDF's own error lines go to UART0, not to klog, so the first failing write
 * of a mount is also named here, with the status the card answered. */
static uint8_t s_csd_wp;
static uint32_t s_last_write_arg;
static bool    s_write_err;
static bool    s_write_err_logged;
#if DUNEOS_SD_SDMMC == 0
static sdctl_wstat_t s_wstat;
#endif

static __attribute__((noinline)) void sd_log_write_failure(const sdmmc_command_t *cmd,
                                                           esp_err_t err, uint16_t r2)
{
    s_write_err = true;
    if (s_write_err_logged) return;
    s_write_err_logged = true;
    char names[96];
    bool write = cmd->opcode == MMC_WRITE_BLOCK_SINGLE ||
                 cmd->opcode == MMC_WRITE_BLOCK_MULTIPLE;
    klog_w(TAG, "SD write failed: cmd %u err 0x%x, card status 0x%04x (%s), write arg 0x%x",
           (unsigned)cmd->opcode, (unsigned)err, (unsigned)r2,
           r2 ? sdctl_r2_text(r2, names, sizeof names) : "none",
           (unsigned)(write ? cmd->arg : s_last_write_arg));
}

/* In SPI mode the card's R2 status after a write is the only place a refused
 * write shows when the data-response token was accepted. ESP-IDF judges the write
 * by the second CMD13 it sends; a status that was only on the first is carried into
 * the second here, so the write fails with ESP_ERR_INVALID_RESPONSE and FatFS
 * returns FR_DISK_ERR (-EIO) instead of acknowledging a lost write. SDMMC hosts
 * answer CMD13 with the native R1 status, a different layout that ESP-IDF
 * waits on itself, so only the write command's own error counts there. */
static __attribute__((noinline)) void sd_note_transaction(sdmmc_command_t *cmd, esp_err_t err)
{
    if (cmd->opcode == MMC_SEND_CSD) {
        s_csd_wp = err != ESP_OK ? 0
                   : (cmd->data && cmd->datalen == 16)
                         ? sdctl_csd_wp_flags((const uint8_t *)cmd->data)
                         : sdctl_csd_wp_flags_native(cmd->response[0]);
        return;
    }
    bool write = cmd->opcode == MMC_WRITE_BLOCK_SINGLE ||
                 cmd->opcode == MMC_WRITE_BLOCK_MULTIPLE;
    if (write) s_last_write_arg = cmd->arg;
#if DUNEOS_SD_SDMMC == 0
    if (cmd->opcode == MMC_SEND_STATUS && err == ESP_OK) {
        uint16_t bad = sdctl_wstat_status(&s_wstat, &cmd->response[0]);
        if (bad) sd_log_write_failure(cmd, err, bad);
        return;
    }
    if (write && err == ESP_OK) sdctl_wstat_wrote(&s_wstat);
    else sdctl_wstat_other(&s_wstat);
#endif
    if (write && err != ESP_OK) sd_log_write_failure(cmd, err, 0);
}

/* Installed as the host's do_transaction, which the card copies at init: every
 * SD command of FatFS, an app's open/read/write and the USB MSC sector callbacks
 * (all go through card->host) is one bounded section, never a whole action.
 * Q3: while the host owns the medium a device-side command would race its FAT
 * cache, so it is refused here too (an fd opened before the host took over);
 * FatFS folds this into EIO (the -EBUSY of Q3 is not reachable from here, see
 * docs/dev/usb-msc-shared-spi.md (d)). The check follows the lock: a task
 * already waiting when the host took over must not run its command. */
static esp_err_t sd_transaction_inner(int slot, sdmmc_command_t *cmd)
{
    if (cmd->opcode == MMC_SEND_STATUS && s_after_read_ok == osal_task_current()) {
        s_after_read_ok = NULL;
        cmd->response[0] = 0;
        return ESP_OK;
    }
    bool holder = s_sd_bus && s_sd_bus_owner == osal_task_current();
    if (s_sd_bus && !holder) {
        if (osal_sem_take(s_sd_bus, DUNEOS_LIVENESS_SD_XFER_MS) != 0)
            return ESP_ERR_TIMEOUT;
        if (host_owns_medium_now()) {
            osal_sem_give(s_sd_bus);
            if (!s_host_busy_logged) {
                s_host_busy_logged = true;
                klog_w(TAG, "SD busy: the USB host owns the medium");
            }
            return ESP_ERR_INVALID_STATE;
        }
        s_host_busy_logged = false;
    }

    int live = duneos_liveness_guard_enter("sd/xfer", DUNEOS_LIVENESS_SD_XFER_MS);
#if DUNEOS_SD_SDMMC
    esp_err_t err = sdmmc_host_do_transaction(slot, cmd);
#else
    esp_err_t err = sdspi_host_do_transaction(slot, cmd);
#endif
    duneos_liveness_guard_leave(live);
    esp_err_t res = sdlw_result(err, cmd->error);
    sd_note_transaction(cmd, res);
    s_after_read_ok = res == ESP_OK && (cmd->opcode == MMC_READ_BLOCK_SINGLE ||
                                        cmd->opcode == MMC_READ_BLOCK_MULTIPLE)
                          ? osal_task_current() : NULL;

    if (s_sd_bus && !holder) osal_sem_give(s_sd_bus);
    return err;
}

/* A failed CMD25 must not be acknowledged (sd_lostwrite.h): ESP-IDF 6.1.1 reuses its error
 * for the ACMD22 that follows, so a card that answers that one makes the write look done.
 * The memo is per task; the table is touched under a spinlock, never across a bus access. */
static sdlw_t           s_lostwrite;
static osal_spinlock_t  s_lostwrite_mux = OSAL_SPINLOCK_INIT;

#ifdef SDPROBE_FAIL_CMD25
/* Board-run probe, never a shipped build (`dbt flash kernel --sd-probe`): one CMD25 is refused
 * before it reaches the card, to prove a failed multi-block write reaches the caller. */
static volatile bool s_probe_fail_cmd25;
#endif

static esp_err_t sd_transaction_guarded(int slot, sdmmc_command_t *cmd)
{
    const void *task = osal_task_current();
    osal_critical_enter(&s_lostwrite_mux);
    int refused = sdlw_before(&s_lostwrite, task, (uint8_t)cmd->opcode);
    osal_critical_exit(&s_lostwrite_mux);
    if (refused) return (esp_err_t)refused;

#ifdef SDPROBE_FAIL_CMD25
    esp_err_t err;
    if (cmd->opcode == MMC_WRITE_BLOCK_MULTIPLE && s_probe_fail_cmd25) {
        s_probe_fail_cmd25 = false;
        klog_w(TAG, "SD probe: this CMD25 is refused on purpose, the card is not touched");
#if DUNEOS_SD_SDMMC
        cmd->error = ESP_ERR_TIMEOUT;   /* the SDMMC host returns 0 and leaves it here */
        err = ESP_OK;
#else
        err = ESP_ERR_TIMEOUT;
#endif
    } else {
        err = sd_transaction_inner(slot, cmd);
    }
#else
    esp_err_t err = sd_transaction_inner(slot, cmd);
#endif

    osal_critical_enter(&s_lostwrite_mux);
    sdlw_after(&s_lostwrite, task, (uint8_t)cmd->opcode, sdlw_result((int)err, (int)cmd->error));
    osal_critical_exit(&s_lostwrite_mux);
    return err;
}

/* SETTINGS-05 mounts and unmounts /sd at run time, so the card pointer and the
 * state below change after boot. */
static uint8_t      s_sd_state = SDCTL_STATE_NO_CARD;
/* The CSD and CID of a card that answered but did not mount, for `sd info`. */
static uint64_t     s_unmountable_bytes;
static char         s_unmountable_name[SDCTL_NAME_MAX];
#if DUNEOS_SD_SDMMC == 0
static bool         s_spi_bus_up;
#endif
static osal_mutex_t s_sd_mgmt;
static osal_mutex_t s_ledger_mutex;

static void ledger_lock(void)   { osal_mutex_lock(s_ledger_mutex); }
static void ledger_unlock(void) { osal_mutex_unlock(s_ledger_mutex); }

/* The FAT backend answers F_GETFD with EINVAL on an open fd: only EBADF means closed. */
static int fd_probe_errno(int fd)
{
    return fcntl(fd, F_GETFL) == -1 ? errno : 0;
}

static int       sd_mount_sequence(bool boot);
static esp_err_t sd_spi_bus_ensure(void);

int duneos_vfs_mount_sd(void)
{
    return sd_mount_sequence(true);
}

/* The raw bring-up: the card answers and its CSD/CID are read, no filesystem is
 * touched. The one place an sdmmc_host_t is built, so every card, mounted at boot,
 * remounted or formatted, issues its commands through sd_transaction_guarded. On a
 * failure the IDF helper has already released the sdspi device. */
#if DUNEOS_SD_SDMMC == 0
#define SD_HOST_DEFAULT() SDSPI_HOST_DEFAULT()

static void sd_host_release(const sdmmc_host_t *host)
{
    if (host->flags & SDMMC_HOST_FLAG_DEINIT_ARG)
        host->deinit_p(host->slot);
    else
        host->deinit();
}
#endif

#if DUNEOS_SD_SDMMC
#define DUNEOS_SD_POWER_UP_MS 10u
#define SD_HOST_DEFAULT() SDMMC_HOST_DEFAULT()

static bool                 s_sdmmc_up;
static bool                 s_sdmmc_slot_used;
static bool                 s_sd_no_card;
static sd_pwr_ctrl_handle_t s_sd_pwr;

/* The LDO is created once and kept (ADR 055 addendum): the card's VDD is the
 * on-chip LDO channel itself. An eject releases nothing but the card; the slot goes at
 * the next bring-up (sd_card_bring_up), and the driver then deletes the controller
 * unless the WiFi companion's slot holds it. So the controller is not remembered here:
 * ESP-IDF 6.1 answers a second sdmmc_host_init() with the one it holds, or makes a new
 * one. Only the slot is tracked, through s_sdmmc_up. */
static esp_err_t sd_sdmmc_host_ensure(void)
{
    if (s_sdmmc_up) return ESP_OK;

    esp_err_t err;
#ifdef DUNEOS_SD_LDO_CHAN
    if (!s_sd_pwr) {
        sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = DUNEOS_SD_LDO_CHAN };
        err = sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_sd_pwr);
        if (err != ESP_OK) {
            klog_e(TAG, "SD LDO channel %d failed: %s", DUNEOS_SD_LDO_CHAN,
                   esp_err_to_name(err));
            return err;
        }
        /* The card is not powered before the channel is: let VDD settle. */
        osal_delay_ms(DUNEOS_SD_POWER_UP_MS);
    }
#endif

    /* ESP-IDF 6.1 answers a second call with the controller it already holds, and
     * forgets a controller it deleted: the driver is the only one that knows. */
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
    s_sdmmc_up = true;
    return ESP_OK;
}

/* The mount, format and remount paths ask for "the bus"; on an SDMMC board that is
 * the controller, its slot and the LDO. */
static esp_err_t sd_spi_bus_ensure(void)
{
    return sd_sdmmc_host_ensure();
}
#endif

static esp_err_t sd_card_bring_up(sdmmc_card_t **out)
{
    sdmmc_host_t host = SD_HOST_DEFAULT();
#if DUNEOS_SD_SDMMC
    host.flags = SDMMC_HOST_FLAG_1BIT | SDMMC_HOST_FLAG_DEINIT_ARG;
#if DUNEOS_SD_BUS_WIDTH == 4
    host.flags |= SDMMC_HOST_FLAG_4BIT;
#endif
    host.slot = DUNEOS_SD_SDMMC_SLOT;
    host.pwr_ctrl_handle = s_sd_pwr;
#endif
#if DUNEOS_SD_SDMMC == 0
    host.slot = DUNEOS_SD_SPI_HOST;
#endif
    host.max_freq_khz = DUNEOS_SD_FREQ_KHZ;
    host.do_transaction = sd_transaction_guarded;
    host.command_timeout_ms = DUNEOS_SD_CMD_TIMEOUT_MS;

#if DUNEOS_SD_SDMMC == 0
    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = DUNEOS_SD_CS_PIN;
    slot_cfg.host_id = DUNEOS_SD_SPI_HOST;
#if DUNEOS_SD_CD_PIN >= 0
    slot_cfg.gpio_cd = DUNEOS_SD_CD_PIN;
#endif
#endif

    sdmmc_card_t *card = malloc(sizeof *card);
    if (!card) return ESP_ERR_NO_MEM;

#if DUNEOS_SD_SDMMC
    esp_err_t err;
    /* A slot that ran a card is rebuilt, not reset: set_card_clk on it before the
     * first transaction asserts in the driver, and after it the data path stays
     * wedged (send_scr 0xffffffff, then idle-state timeouts) whatever width and
     * clock are put back. The LDO stays up. */
    /* ESP-IDF's slot release also tries to delete the controller, which a second
     * registered slot (the WiFi companion) refuses with an error line; it maps that
     * refusal to ESP_OK itself, so the line is noise. */
    esp_log_level_t host_level = esp_log_level_get("SD_HOST");
    esp_log_level_set("SD_HOST", ESP_LOG_NONE);
    if (s_sdmmc_slot_used) {
        err = sdmmc_host_deinit_slot(DUNEOS_SD_SDMMC_SLOT);
        if (err != ESP_OK)
            klog_w(TAG, "SDMMC slot release failed: %s", esp_err_to_name(err));
        s_sdmmc_up = false;
    }
    esp_log_level_set("SD_HOST", host_level);
    err = sd_sdmmc_host_ensure();
    if (err != ESP_OK) {
        free(card);
        return err;
    }
#endif
#if DUNEOS_SD_SDMMC == 0
    esp_err_t err = host.init();
    if (err != ESP_OK) {
        klog_e(TAG, "SD host init failed: %s", esp_err_to_name(err));
        free(card);
        return err;
    }

    int handle = -1;
    err = sdspi_host_init_device(&slot_cfg, &handle);
    if (err != ESP_OK) {
        klog_e(TAG, "SD slot init failed: %s", esp_err_to_name(err));
        free(card);
        return err;
    }

    /* The device handle replaces the slot number from here on, and the card keeps
     * a copy of the host it was initialised with. */
    host.slot = handle;
#endif
#if DUNEOS_SD_SDMMC
    /* A board with no card-detect line learns "no card" from CMD0/CMD8 timing out;
     * the driver logs that as three errors, which reads as a fault at every boot. */
    esp_log_level_t common_level = esp_log_level_get("sdmmc_common");
    esp_log_level_set("sdmmc_common", ESP_LOG_NONE);
    err = sdmmc_card_init(&host, card);
    esp_log_level_set("sdmmc_common", common_level);
    s_sdmmc_slot_used = true;
    s_sd_no_card = (err == ESP_ERR_TIMEOUT);
    if (s_sd_no_card) {
        free(card);
        return err;
    }
#else
    err = sdmmc_card_init(&host, card);
#endif
    if (err != ESP_OK) {
        klog_e(TAG, "sdmmc_card_init failed: %s", esp_err_to_name(err));
#if DUNEOS_SD_SDMMC == 0
        sd_host_release(&host);
#endif
        free(card);
        return err;
    }
    *out = card;
    return ESP_OK;
}

static void sd_card_release(sdmmc_card_t *card)
{
    if (!card) return;
#if DUNEOS_SD_SDMMC == 0
    sd_host_release(&card->host);
#endif
    free(card);
}

/* A card is only ever erased by an explicit FORMAT, never by a boot or a remount
 * that could not read it: this mount never formats. The first one also puts the
 * volume on the mount table, where it stays: an eject leaves it with no volume
 * and every path on it answers -ENOENT. 0, -ENODEV when no FAT volume mounts, or
 * another -errno. */
static int sd_fs_mount(sdmmc_card_t *card)
{
    if (!s_fat) {
        duneos_fat_t *fat = duneos_fat_create();
        if (!fat) return -ENOMEM;
        int rc = duneos_vfs_mount_native(SD_MOUNT_POINT, &duneos_fat_backend, fat);
        if (rc != 0) return rc;
        s_fat = fat;
    }
    return duneos_fat_mount(s_fat, card);
}

static void sd_remember_card(const sdmmc_card_t *card)
{
    s_unmountable_bytes = (uint64_t)card->csd.capacity * card->csd.sector_size;
    memset(s_unmountable_name, 0, sizeof s_unmountable_name);
    memcpy(s_unmountable_name, card->cid.name, SDCTL_NAME_MAX - 1);
}

static void sd_adopt_card(sdmmc_card_t *card)
{
    s_card       = card;
    s_sd_mounted = true;
    s_sd_state   = SDCTL_STATE_MOUNTED;
    s_write_err        = false;
    s_write_err_logged = false;
    register_mount(SD_MOUNT_POINT);
#if DUNEOS_SD_SDMMC
    klog_i(TAG, "SD mounted at %s — %s %.1f GB, %d-bit, %d kHz",
           SD_MOUNT_POINT,
           s_card->cid.name,
           (double)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size)
               / (1024.0 * 1024.0 * 1024.0),
           1 << s_card->log_bus_width,
           s_card->real_freq_khz);
#else
    klog_i(TAG, "SD mounted at %s — %s %.1f GB",
           SD_MOUNT_POINT,
           s_card->cid.name,
           (double)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size)
               / (1024.0 * 1024.0 * 1024.0));
#endif
}

/* A volume that would not mount is -EIO to the callers, as it always was; the
 * rest is the driver's own -errno. */
static int sd_fs_mount_errno(int rc)
{
    return rc == -ENODEV ? -EIO : rc;
}

/* SD-WAKE-01: a card a reset left inside a data block ignores every command until
 * it is drained (sd_wake.c). The bytes go through a temporary device at the init
 * clock with the chip select driven by hand; each step holds the bus so the
 * display and the radio on a shared SPI2 cannot slip a transaction in while the
 * card's select is low, and their selects are never touched. */
#if DUNEOS_SD_SDMMC == 0
static const int s_sd_wake_clock = 400000;  /* the init clock: 400 kHz or below, SD spec */
#define DUNEOS_SD_WAKE_LOCK_MS   1000u
#define SD_WAKE_CHUNK            64u

typedef struct {
    spi_device_handle_t dev;
    uint8_t            *tx;
    uint8_t            *rx;
} sd_wake_hw_t;

static int sd_wake_chunks(sd_wake_hw_t *h, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    for (size_t off = 0; off < n; off += SD_WAKE_CHUNK) {
        size_t c = n - off < SD_WAKE_CHUNK ? n - off : SD_WAKE_CHUNK;
        memset(h->tx, 0xFF, c);
        if (tx && off < tx_len) {
            size_t k = tx_len - off < c ? tx_len - off : c;
            memcpy(h->tx, tx + off, k);
        }
        spi_transaction_t t = {
            .length    = c * 8,
            .tx_buffer = h->tx,
            .rx_buffer = rx ? h->rx : NULL,
        };
        int live = duneos_liveness_guard_enter("sd/wake", DUNEOS_LIVENESS_SD_XFER_MS);
        esp_err_t e = spi_device_polling_transmit(h->dev, &t);
        duneos_liveness_guard_leave(live);
        if (e != ESP_OK) return -EIO;
        if (rx) memcpy(rx + off, h->rx, c);
    }
    return 0;
}

/* The card lets go of MISO eight clocks after its select rises: one 0xFF byte before the
 * bus goes back, or it would hold the line against the next device (the T-Embed's CC1101). */
static int sd_wake_step(sd_wake_hw_t *h, bool select, const uint8_t *tx, size_t tx_len,
                        uint8_t *rx, size_t n)
{
    if (spi_device_acquire_bus(h->dev, OSAL_WAIT_FOREVER) != ESP_OK) return -EIO;
    if (select) duneos_hal_gpio_set_level(DUNEOS_SD_CS_PIN, 0);
    int rc = sd_wake_chunks(h, tx, tx_len, rx, n);
    duneos_hal_gpio_set_level(DUNEOS_SD_CS_PIN, 1);
    if (select && rc == 0) rc = sd_wake_chunks(h, NULL, 0, NULL, 1);
    spi_device_release_bus(h->dev);
    return rc;
}

static int sd_wake_io_clocks(void *ctx, size_t n)
{
    return sd_wake_step(ctx, false, NULL, 0, NULL, n);
}

static int sd_wake_io_xfer(void *ctx, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    return sd_wake_step(ctx, true, tx, tx_len, rx, n);
}

static int sd_wake_card(bool force_full, sd_wake_result_t *r)
{
    memset(r, 0, sizeof *r);
    if (duneos_vfs_sd_bus_lock(DUNEOS_SD_WAKE_LOCK_MS) != 0) return -ETIMEDOUT;

    sd_wake_hw_t h = {0};
    int rc = -ENOMEM;
    h.tx = osal_mem_alloc(2 * SD_WAKE_CHUNK, OSAL_MEM_DMA);
    if (h.tx) {
        h.rx = h.tx + SD_WAKE_CHUNK;
        spi_device_interface_config_t dc = {
            .clock_speed_hz = s_sd_wake_clock,
            .mode           = 0,
            .spics_io_num   = -1,
            .queue_size     = 1,
        };
        rc = -EIO;
        if (spi_bus_add_device(DUNEOS_SD_SPI_HOST, &dc, &h.dev) == ESP_OK) {
            duneos_hal_gpio_set_level(DUNEOS_SD_CS_PIN, 1);
            duneos_hal_gpio_set_dir(DUNEOS_SD_CS_PIN, DUNEOS_GPIO_DIR_OUTPUT);
            /* SDSPI claims this pad itself at the mount: ours must not make it a conflict. */
            duneos_hal_gpio_revoke(DUNEOS_SD_CS_PIN);
            /* A card does not drive its data-out until the first CMD0: without a pull-up the
             * undriven line may read 0x00, which is the card's busy level. */
            if (duneos_hal_gpio_set_pull(DUNEOS_SD_MISO_PIN, DUNEOS_GPIO_PULL_UP) != 0)
                klog_w(TAG, "SD MISO: no internal pull-up on this pin, the board needs one");
            sd_wake_io_t io = { &h, sd_wake_io_clocks, sd_wake_io_xfer };
            rc = sd_wake_run(&io, force_full, r);
            if (r->full && rc == 0)
                klog_w(TAG, "SD card drained and idle (%u bytes at 400 kHz)", (unsigned)r->bytes);
            else if (rc == -EIO || rc == -EBUSY)
                klog_w(TAG, "SD card %s (%u bytes)",
                       rc == -EBUSY ? "stays busy, no command sent" : "answers but does not go idle",
                       (unsigned)r->bytes);
            else if (force_full)
                klog_w(TAG, "SD wake after a failed bring-up: %d (%u bytes)", rc, (unsigned)r->bytes);
            spi_bus_remove_device(h.dev);
        }
        osal_mem_free(h.tx);
    }
    duneos_vfs_sd_bus_unlock();
    return rc;
}
#endif

static bool s_quiesce_registered;
static bool s_quiesced;

void duneos_vfs_sd_quiesce(void)
{
    if (!s_sd_bus || s_quiesced || duneos_liveness_guard_rebooting()) return;
    s_quiesced = true;
    (void)osal_sem_take(s_sd_bus, DUNEOS_SD_QUIESCE_MS);
}

static void sd_quiesce_handler(void)
{
    duneos_vfs_sd_quiesce();
}

static int sd_mount_card(bool boot)
{
    sdmmc_card_t *card = NULL;
#if DUNEOS_SD_SDMMC == 0
    sd_wake_result_t wr;
    int wrc = sd_wake_card(false, &wr);
    /* A card busy at the first look may be a CMD18 over zero sectors: the full run's CMD12 frees
     * it. A line that never showed a byte but 0x00 is held low, and nothing frees that. */
    if (wrc == -EBUSY && wr.nonzero) wrc = sd_wake_card(true, &wr);
    bool skip_retry = false;
    if (!sd_wake_mount_may_proceed(wrc, &wr, boot && esp_reset_reason() == ESP_RST_POWERON)) {
        s_sd_state = sd_admin_state_after_mount(SD_MOUNT_NO_CARD, boot, s_sd_state);
        klog_e(TAG, "SD mount skipped: the card stays busy, no command sent");
        return -ETIMEDOUT;
    }
    if (wrc == -EBUSY) {
        klog_w(TAG, "SD line reads only 0x00 at power-on: card not yet driving, going on");
        skip_retry = true;
    }
#endif
    esp_err_t err = sd_card_bring_up(&card);
#if DUNEOS_SD_SDMMC == 0
    if (err != ESP_OK && wrc != -ENODEV && !skip_retry && sd_wake_card(true, &wr) == 0) {
        klog_w(TAG, "SD bring-up failed (%s); card woken, trying once more",
               esp_err_to_name(err));
        err = sd_card_bring_up(&card);
    }
#endif
    if (err != ESP_OK) {
        s_sd_state = sd_admin_state_after_mount(SD_MOUNT_NO_CARD, boot, s_sd_state);
#if DUNEOS_SD_SDMMC
        if (s_sd_no_card) return duneos_esp_err_to_errno(err);
#endif
        klog_e(TAG, "SD mount failed: %s", esp_err_to_name(err));
        return duneos_esp_err_to_errno(err);
    }

    int rc = sd_fs_mount(card);
    if (rc != 0) {
        sd_mount_outcome_t outcome = rc == -ENODEV ? SD_MOUNT_BAD_FS : SD_MOUNT_NO_CARD;
        if (outcome == SD_MOUNT_BAD_FS) sd_remember_card(card);
        sd_card_release(card);
        s_sd_state = sd_admin_state_after_mount(outcome, boot, s_sd_state);
        klog_e(TAG, "SD mount failed: %d", rc);
        if (rc == -ENODEV)
            klog_e(TAG, "Is a FAT-formatted SD card inserted? (sd format --yes)");
        return sd_fs_mount_errno(rc);
    }

    sd_adopt_card(card);
    return 0;
}

/* Only the boot mount owns the sibling chip-selects and may give the bus back; a
 * remount finds the bus up, or brings it up, and never frees it. */
static int sd_mount_sequence(bool boot)
{
    if (!s_sd_bus) {
        s_sd_bus = osal_sem_create_binary();
        if (s_sd_bus) osal_sem_give(s_sd_bus);
    }
    if (!s_sd_mgmt) s_sd_mgmt = osal_mutex_create();
    if (!s_quiesce_registered && esp_register_shutdown_handler(sd_quiesce_handler) == ESP_OK)
        s_quiesce_registered = true;
    if (!s_ledger_mutex) {
        s_ledger_mutex = osal_mutex_create();
        sd_admin_set_lock(ledger_lock, ledger_unlock);
        sd_admin_set_fd_probe(fd_probe_errno);
    }

#if DUNEOS_SD_SIBLING_CS_COUNT > 0
    if (boot) {
        /* Chip-selects float after reset; a selected sibling drives MISO while
         * the SD answers (sdmmc_send_cmd 0x108 on the shared t-embed bus). */
        static const int sibling_cs[] = DUNEOS_SD_SIBLING_CS_PINS;
        for (size_t i = 0; i < sizeof(sibling_cs) / sizeof(sibling_cs[0]); i++) {
            const int pin = sibling_cs[i];
            int e = duneos_hal_gpio_release(pin, DUNEOS_GPIO_PULL_UP);
            if (e == 0)
                e = duneos_hal_gpio_set_level(pin, 1);
            if (e == 0)
                e = duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_OUTPUT);
            /* gpio_reset_pin() left the pull-up on and gpio_set_direction() kept it: set_dir clears
             * it, and a sibling whose output ESP-IDF later disables must not float on the bus. */
            if (e == 0)
                e = duneos_hal_gpio_set_pull(pin, DUNEOS_GPIO_PULL_UP);
            /* The device's own driver claims the pad when it opens; a reservation of ours
             * would print a conflict then. */
            if (e == 0)
                e = duneos_hal_gpio_revoke(pin);
            if (e != 0)
                klog_w(TAG, "SD: cannot hold sibling CS %d high: %s",
                       sibling_cs[i], strerror(errno));
        }
    }
#endif

    esp_err_t bus = sd_spi_bus_ensure();
    if (bus != ESP_OK) return duneos_esp_err_to_errno(bus);

    int err = sd_mount_card(boot);
/* An SDMMC board has no SPI bus to give back: its host and LDO are never released. */
#if DUNEOS_SD_SDMMC == 0
#if !DUNEOS_SD_BUS_SHARED
    if (err != 0 && boot) {
        /* Only when this bus is ours alone. On a shared bus the SD mount owns
         * spi_bus_initialize and the display and raw devices merely attach
         * (bspgen: "drv_spi attaches instead of init"), so freeing it here
         * takes them down over an absent card — a non-fatal condition. The
         * t-embed showed it as st7789 spi_bus_add_device: ESP_ERR_INVALID_STATE
         * and a black screen whenever no card was inserted. */
        spi_bus_free(DUNEOS_SD_SPI_HOST);
        s_spi_bus_up = false;
    }
#endif
#endif
    return err;
}

/* A failed boot mount on a bus that is ours alone gives it back, so a remount or a
 * format of an unmounted card must bring it up again before attaching the card. */
#if DUNEOS_SD_SDMMC == 0
static esp_err_t sd_spi_bus_ensure(void)
{
    if (s_spi_bus_up) return ESP_OK;
    spi_bus_config_t bus_cfg = {
        .mosi_io_num     = DUNEOS_SD_MOSI_PIN,
        .miso_io_num     = DUNEOS_SD_MISO_PIN,
        .sclk_io_num     = DUNEOS_SD_CLK_PIN,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = 4096,
    };

    esp_err_t err = spi_bus_initialize(DUNEOS_SD_SPI_HOST, &bus_cfg,
                                       SDSPI_DEFAULT_DMA);
    if (err != ESP_OK) {
        klog_e(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_spi_bus_up = true;
    return ESP_OK;
}
#endif

/* ----- SETTINGS-05: eject, remount, format, info (ADR 055) ------------------
 * None of these frees the SPI bus: on the T-Embed the display and the CC1101 are
 * attached to it, and on the CardPuter a remount would only bring it up again.
 * Releasing the card detaches the sdspi device and nothing else
 * (sdspi_host_remove_device). */

static void sd_forget_card(void)
{
    s_card       = NULL;
    s_sd_mounted = false;
    s_sd_state   = SDCTL_STATE_EJECTED;
    s_csd_wp     = 0;
    unregister_mount(SD_MOUNT_POINT);
}

static int sd_unmount_locked(void)
{
    duneos_fat_unmount(s_fat);
    sd_card_release(s_card);
    sd_forget_card();
    return 0;
}

int duneos_vfs_sd_eject(void)
{
    osal_mutex_lock(s_sd_mgmt);
    int rc = s_sd_mounted ? sd_unmount_locked() : -ENODEV;
    osal_mutex_unlock(s_sd_mgmt);
    if (rc == 0) klog_i(TAG, "SD ejected");
    return rc;
}

#if DUNEOS_SD_SDMMC
bool duneos_vfs_sd_card_gone(void)
{
    osal_mutex_lock(s_sd_mgmt);
    bool gone = s_sd_mounted && s_card && sdmmc_get_status(s_card) != ESP_OK;
    osal_mutex_unlock(s_sd_mgmt);
    return gone;
}
#endif

int duneos_vfs_sd_remount(void)
{
    osal_mutex_lock(s_sd_mgmt);
#if DUNEOS_SD_SDMMC
    if (s_sd_mounted && s_card && sdmmc_get_status(s_card) != ESP_OK)
        sd_unmount_locked();
#endif
    int rc = s_sd_mounted ? -EALREADY : sd_mount_sequence(false);
    osal_mutex_unlock(s_sd_mgmt);
    return rc;
}

/* BS_VolLab of the fresh volume, on the raw card: the boot sector sits at LBA 0, or
 * behind the MBR f_mkfs writes. FF_USE_LABEL is off, so f_setlabel is not there. */
static int sd_write_label(sdmmc_card_t *card, const char *label)
{
    if (!label) return 0;
    if (card->csd.sector_size != 512) return -ENOTSUP;
    uint8_t *sec = osal_mem_alloc(512, OSAL_MEM_DMA);
    if (!sec) return -ENOMEM;
    int rc = -ENOENT;
    uint32_t lba = 0;
    for (int hop = 0; hop < 2; hop++) {
        if (sdmmc_read_sectors(card, sec, lba, 1) != ESP_OK) { rc = -EIO; break; }
        rc = sd_admin_boot_label_set(sec, label);
        if (rc == 0) {
            if (sdmmc_write_sectors(card, sec, lba, 1) != ESP_OK) rc = -EIO;
            break;
        }
        if (rc != -ENOENT) break;
        lba = sd_admin_mbr_first_lba(sec);
        if (lba == 0) break;
    }
    osal_mem_free(sec);
    return rc;
}

/* SDTOOL-01: FORMAT while nothing is mounted. The card is brought up raw, formatted
 * on a drive number of its own and mounted; every command goes through
 * sd_transaction_guarded, and the SPI bus is never freed. */
typedef struct {
    sdmmc_card_t *card;
    const char   *label;
} sd_format_ctx_t;

static int sd_fmt_bring_up(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    esp_err_t err = sd_spi_bus_ensure();
    if (err == ESP_OK) err = sd_card_bring_up(&f->card);
    if (err == ESP_OK) {
        sd_remember_card(f->card);
        return 0;
    }
    switch (err) {
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_TIMEOUT:       return -ETIMEDOUT;
    case ESP_ERR_INVALID_STATE: return -EBUSY;
    default:                    return -ENODEV;
    }
}

static int sd_fmt_mkfs(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    return duneos_fat_mkfs_card(f->card);
}

static int sd_fmt_write_label(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    return sd_write_label(f->card, f->label);
}

static int sd_fmt_mount(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    int rc = sd_fs_mount(f->card);
    if (rc != 0) return sd_fs_mount_errno(rc);
    sd_adopt_card(f->card);
    return 0;
}

static void sd_fmt_release(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    sd_card_release(f->card);
    f->card = NULL;
}

static const sd_format_ops_t s_format_ops = {
    .bring_up    = sd_fmt_bring_up,
    .mkfs        = sd_fmt_mkfs,
    .write_label = sd_fmt_write_label,
    .mount       = sd_fmt_mount,
    .release     = sd_fmt_release,
};

/* A failed format leaves the volume unusable (Q6): a mounted one is taken off the
 * bus and reported ejected, so the panel offers Remount; a raw one is reported
 * unmountable. `label` is a normalized volume label, or NULL for none. */
int duneos_vfs_sd_format(const char *label)
{
    osal_mutex_lock(s_sd_mgmt);
    int rc;
    if (!s_sd_mounted) {
        klog_i(TAG, "SD format started (not mounted)");
        sd_format_ctx_t f = { .card = NULL, .label = label };
        rc = sd_admin_format_unmounted(&s_format_ops, &f, &s_sd_state);
    } else {
        klog_i(TAG, "SD format started");
        rc = duneos_fat_format(s_fat);
        if (rc != 0)
            sd_unmount_locked();
        else if (label)
            rc = sd_write_label(s_card, label);
    }
    if (rc == 0) klog_i(TAG, "SD formatted");
    else klog_e(TAG, "SD format failed (%d)", rc);
    osal_mutex_unlock(s_sd_mgmt);
    return rc;
}

static void sd_fill_fs(sdctl_info_t *out)
{
    duneos_fat_info_t fi;
    if (duneos_fat_info(s_fat, &fi) != 0) return;
    out->fs_total      = fi.total_bytes;
    out->fs_free       = fi.free_bytes;
    out->fat_type      = fi.fat_type;
    out->cluster_bytes = fi.cluster_bytes;
}

/* FF_USE_LABEL is CONFIG_FATFS_USE_LABEL and the project does not set it, so
 * f_getlabel is not there: the label comes from the boot sector, behind the MBR
 * when the card has one. */
static void sd_fill_label(sdctl_info_t *out)
{
    if (s_card->csd.sector_size != 512) return;
    uint8_t *sec = osal_mem_alloc(512, OSAL_MEM_DMA);
    if (!sec) return;
    uint32_t lba = 0;
    for (int hop = 0; hop < 2; hop++) {
        if (sdmmc_read_sectors(s_card, sec, lba, 1) != ESP_OK) break;
        if (sd_admin_boot_label(sec, out->label) == 0) break;
        lba = sd_admin_mbr_first_lba(sec);
        if (lba == 0) break;
    }
    osal_mem_free(sec);
}

void duneos_vfs_sd_info(struct sdctl_info *out)
{
    memset(out, 0, sizeof *out);
    out->open_handles = sd_admin_open_count();
    bool host = host_owns_medium_now();
    if (host) out->usb |= SDCTL_USB_MSC_OWNS;
    if (sd_admin_mtp_session()) out->usb |= SDCTL_USB_MTP_SESSION;
    if (s_host_owns_medium) out->usb |= SDCTL_USB_MSC_BUILT;

    if (!s_sd_mgmt || osal_mutex_trylock(s_sd_mgmt) != 0) {
        out->state = s_sd_state;
        return;
    }
    out->state = s_sd_state;
    if (s_sd_mounted && s_card) {
        out->card_bytes = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
        memcpy(out->card_name, s_card->cid.name, SDCTL_NAME_MAX - 1);
        out->health = s_csd_wp | (s_write_err ? SDCTL_HEALTH_WRITE_ERR : 0);
        if (!host) {
            sd_fill_fs(out);
            sd_fill_label(out);
        }
    } else if (s_sd_state == SDCTL_STATE_UNMOUNTABLE) {
        out->card_bytes = s_unmountable_bytes;
        memcpy(out->card_name, s_unmountable_name, SDCTL_NAME_MAX - 1);
        out->health = s_csd_wp;
    }
    osal_mutex_unlock(s_sd_mgmt);
}

bool duneos_vfs_sd_mounted(void)
{
    return s_sd_mounted;
}

int duneos_vfs_sd_space(uint64_t *total, uint64_t *free_bytes)
{
    duneos_fat_info_t fi;
    int rc = s_fat ? duneos_fat_info(s_fat, &fi) : -ENODEV;
    if (rc == 0) {
        *total      = fi.total_bytes;
        *free_bytes = fi.free_bytes;
    }
    return rc;
}

bool duneos_vfs_sd_msc_registered(void)
{
    return s_host_owns_medium != NULL;
}

bool duneos_vfs_sd_host_owns(void)
{
    return host_owns_medium_now();
}
#endif /* DUNEOS_HAS_SD */

int duneos_vfs_path_busy(const char *path)
{
#if DUNEOS_HAS_SD
    return duneos_msc_path_gate(path, host_owns_medium_now());
#else
    (void)path;
    return 0;
#endif
}

/* -------------------------------------------------------------------------
 * board.info — written at boot so apps can discover hardware capabilities
 * ---------------------------------------------------------------------- */

#ifdef DUNEOS_HAVE_DISPLAY
#define BOARD_INFO_BUF 768
#else
/* A display-less board prints the head, the capability keys and the I2C pins.
 * It gained this write on its boot path with ADR 045, so its frame is kept
 * small (LEG-37): the formatter reuses this one buffer for every chunk. */
#define BOARD_INFO_BUF 128
#endif

typedef struct {
    const char *path;
    int         fd;
} info_file_t;

static void board_info_emit(void *ctx, const char *buf, int n)
{
    write(((info_file_t *)ctx)->fd, buf, (size_t)n);
}

#ifdef DUNEOS_HAVE_DISPLAY
static const board_info_display_t k_info_display = {
    .width      = DUNEOS_DISPLAY_WIDTH,
    .height     = DUNEOS_DISPLAY_HEIGHT,
#ifdef CONFIG_DUNEOS_DRV_FB
    .fb         = true,
#endif
#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
    .spi_host   = BOARD_INFO_NO_SPI,
    .rst        = DUNEOS_DISPLAY_RST_PIN,
    .bl         = DUNEOS_DISPLAY_BL_PIN,
    .rotation   = DUNEOS_DISPLAY_ROTATION,
#else
    .spi_host   = (int)DUNEOS_DISPLAY_SPI_HOST,
    .mosi       = DUNEOS_DISPLAY_MOSI_PIN,
    .clk        = DUNEOS_DISPLAY_CLK_PIN,
    .cs         = DUNEOS_DISPLAY_CS_PIN,
    .dc         = DUNEOS_DISPLAY_DC_PIN,
    .rst        = DUNEOS_DISPLAY_RST_PIN,
    .bl         = DUNEOS_DISPLAY_BL_PIN,
    .freq_hz    = DUNEOS_DISPLAY_FREQ_HZ,
    .rotation   = DUNEOS_DISPLAY_ROTATION,
    .madctl     = DUNEOS_DISPLAY_MADCTL,
    .swap_xy    = DUNEOS_DISPLAY_SWAP_XY,
    .col_offset = DUNEOS_DISPLAY_COL_OFFSET,
    .row_offset = DUNEOS_DISPLAY_ROW_OFFSET,
    .bus_shared = DUNEOS_DISPLAY_BUS_SHARED,
#endif
};
#endif

static const board_info_facts_t k_info_facts = {
    .board     = DUNEOS_BOARD_NAME,
    .psram_mb  = DUNEOS_PSRAM_SIZE_MB,
    .sd_slot   = DUNEOS_HAS_SD,
    .battery   = DUNEOS_HAS_BATTERY,
    .wifi      = DUNEOS_HAS_WIFI,
    .backlight = DUNEOS_HAS_BACKLIGHT,
#ifdef DUNEOS_HAVE_DISPLAY
    .display   = &k_info_display,
#endif
#ifdef CONFIG_DUNEOS_DRV_I2C
    /* I2C0 pins, so apps (e.g. i2cscope's bus sniffer) can find SCL/SDA at
     * runtime instead of hardcoding board-specific GPIO numbers. */
    .has_i2c0  = true,
    .i2c0_scl  = DUNEOS_I2C0_SCL_PIN,
    .i2c0_sda  = DUNEOS_I2C0_SDA_PIN,
#endif
};

static int board_info_read(void *ctx, char *buf, size_t n)
{
    return (int)read(((info_file_t *)ctx)->fd, buf, n);
}

static int board_info_open(void *ctx, bool for_write)
{
    info_file_t *f = ctx;
    f->fd = for_write ? open(f->path, O_WRONLY | O_CREAT | O_TRUNC, 0644)
                      : open(f->path, O_RDONLY);
    return f->fd < 0 ? -errno : 0;
}

static void board_info_close(void *ctx)
{
    close(((info_file_t *)ctx)->fd);
}

static const board_info_io_t k_info_io = {
    .open = board_info_open, .read = board_info_read,
    .emit = board_info_emit, .close = board_info_close,
};

static void write_board_info(const char *path, size_t heap_free)
{
    char buf[BOARD_INFO_BUF];
    info_file_t file = { .path = path };

    int rc = board_info_sync(&k_info_facts, (unsigned)heap_free, buf, sizeof(buf),
                             &k_info_io, &file);
    if (rc == -EMSGSIZE)
        klog_w(TAG, "board.info: a chunk does not fit %d B (%d)", BOARD_INFO_BUF, rc);
}

/* duneos_vfs_mount_tmp() lives in vfs_tmp.c */
/* duneos_vfs_mount_dev() lives in vfs_dev.c */

/* -------------------------------------------------------------------------
 * Top-level init / deinit
 * ---------------------------------------------------------------------- */

#if defined(CONFIG_DUNEOS_DRV_USB_MSC) || defined(CONFIG_DUNEOS_DRV_USB_MTP) || defined(CONFIG_DUNEOS_DRV_USB_CDC)
/* Declared in drv_usb.c — compiled only when USB drivers are enabled. */
extern void drv_usb_preinit(void);
#endif
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
/* SPEC-usb-01: reads and consumes the one-shot RTC USB-mode flag. True = bring
 * up TinyUSB (mode A); false = leave the internal PHY on USB-Serial-JTAG. */
extern bool drv_usb_boot_wants_tinyusb(void);
#ifdef DUNEOS_USB_OTG_PHY
/* Mode B on a chip whose connector is shared with USB-Serial-JTAG: the shell's console. */
extern void drv_usb_mode_b_console(void);
#endif
#endif

#ifdef SDPROBE_FAIL_CMD25
/* One file under /sd/duneos-test, written in one 1024-byte write() (two sectors, so FatFS issues
 * one CMD25): the first attempt is refused on purpose and must fail, the second must work. Only
 * runs when /sd/duneos-test/.fail-cmd25 exists, and deletes it. */
static void sd_probe_run(void)
{
    if (!s_sd_mounted || unlink(SD_MOUNT_POINT "/duneos-test/.fail-cmd25") != 0) return;
    static uint8_t block[1024] __attribute__((aligned(64)));
    memset(block, 0x5a, sizeof block);
    const char *path = SD_MOUNT_POINT "/duneos-test/probe.bin";
    for (int round = 0; round < 2; round++) {
        s_probe_fail_cmd25 = round == 0;
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        long n = fd < 0 ? -1 : (long)write(fd, block, sizeof block);
        int c = fd < 0 ? -1 : close(fd);
        klog_w(TAG, "SD probe round %d: write %ld close %d", round, n, c);
    }
    s_probe_fail_cmd25 = false;
    unlink(path);
}
#endif

int duneos_vfs_init(void)
{
    if (s_initialized) return -EBUSY;

#if defined(CONFIG_DUNEOS_DRV_USB_MSC) || defined(CONFIG_DUNEOS_DRV_USB_MTP) || defined(CONFIG_DUNEOS_DRV_USB_CDC)
    /* Must be first: with CONFIG_ESP_CONSOLE_USB_CDC=y the _write() hook routes
     * printf/klog through TinyUSB CDC.  TinyUSB must be up before the first
     * console write or those bytes are silently dropped (pre-init) or crash. */
#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    /* SPEC-usb-01: consume the one-shot USB-mode flag BEFORE any USB bring-up.
     * Mode B skips TinyUSB entirely, leaving the internal PHY on
     * USB-Serial-JTAG (esptool-friendly, no MSC). The flag clears on read and
     * on power-on reset, so a cold power cycle always returns to mode A. */
    if (drv_usb_boot_wants_tinyusb())
        drv_usb_preinit();
#ifdef DUNEOS_USB_OTG_PHY
    else
        drv_usb_mode_b_console();
#endif
#else
    drv_usb_preinit();
#endif
#endif

    /* Flash is the primary storage — required for boot */
    int err = duneos_vfs_mount_flash();
    if (err != 0) return err;

    /* Copy firmware-embedded blobs to /bin/ on first boot */
    duneos_vfs_provision_flash();

    /* /data is best-effort — old partition tables simply don't have it */
    duneos_vfs_mount_data();

#if DUNEOS_HAS_SD
    /* SD is secondary — failure is non-fatal (flash is sufficient) */
    err = duneos_vfs_mount_sd();
    if (err != 0) {
#if DUNEOS_SD_SDMMC
        if (s_sd_no_card)
            klog_i(TAG, "no SD card — running from root LittleFS only");
        else
#endif
        klog_w(TAG, "SD unavailable — running from root LittleFS only");
    }
#endif

    err = duneos_vfs_mount_tmp();
    if (err != 0) return err;
    register_mount("/tmp");

    err = duneos_vfs_mount_dev();
    if (err != 0) return err;
    register_mount("/dev");

    s_initialized = true;

    /* Measured once, so /board.info and /sd/board.info report the same heap. */
    osal_mem_info_t heap_info;
    osal_mem_info(OSAL_MEM_BYTE, &heap_info);
    size_t heap_free = heap_info.total_free;
    write_board_info(FLASH_MOUNT_POINT "/board.info", heap_free);
    if (s_sd_mounted)
        write_board_info(SD_MOUNT_POINT "/board.info", heap_free);

    klog_i(TAG, "VFS ready (/ %s%s/tmp /dev)",
           s_data_mounted ? "/data " : "",
           s_sd_mounted ? "/sd " : "");
#ifdef SDPROBE_FAIL_CMD25
    sd_probe_run();
#endif
    return 0;
}

int duneos_vfs_deinit(void)
{
    if (!s_initialized) return -EINVAL;

#if DUNEOS_HAS_SD
    if (s_sd_mounted) {
        duneos_fat_unmount(s_fat);
        sd_card_release(s_card);
#if DUNEOS_SD_SDMMC == 0
#if !DUNEOS_SD_BUS_SHARED
        spi_bus_free(DUNEOS_SD_SPI_HOST);   /* see the mount path above */
        s_spi_bus_up = false;
#endif
#endif
        s_card       = NULL;
        s_sd_mounted = false;
        s_sd_state   = SDCTL_STATE_EJECTED;
        s_csd_wp     = 0;
    }
#endif

    if (s_data_mounted) {
        duneos_lfs_unmount(s_data_fs);
        s_data_mounted = false;
    }

    if (s_flash_mounted) {
        duneos_lfs_unmount(s_root_fs);
        s_flash_mounted = false;
    }

    s_initialized = false;
    klog_i(TAG, "VFS unmounted");
    return 0;
}
