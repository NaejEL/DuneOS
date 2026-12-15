#include "duneos/vfs.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/msc_guard.h"
#include "duneos/sd_admin.h"
#include "duneos/sd_ioctl.h"

#include "esp_vfs_fat.h"
#include "vfs_fat_internal.h"
#include "esp_littlefs.h"
#include "esp_partition.h"
#include "duneos/osal.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "sdmmc_cmd.h"
#include "diskio_sdmmc.h"

#include "board_config.h"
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

/* LittleFS is the root filesystem ("/"). esp_vfs uses "" as the base path for a
 * root mount; the sub-mounts (/sd, /tmp, /dev) still win via longest-prefix
 * matching. FLASH_MOUNT_POINT is the prefix used for path building (so
 * FLASH_MOUNT_POINT "/bin" == "/bin"); FLASH_MOUNT_NAME is the registry/log name. */
#define FLASH_MOUNT_POINT   ""
#define FLASH_MOUNT_NAME    "/"
#define FLASH_PARTITION     "sysbin"
#define DATA_MOUNT_POINT    "/data"
#define DATA_PARTITION      "userdata"
#define SD_MOUNT_POINT      "/sd"
#define SD_MAX_FILES        8

static sdmmc_card_t *s_card          = NULL;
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

int duneos_vfs_list_mounts(char (*out)[32], int max)
{
    int n = s_mount_count < max ? s_mount_count : max;
    for (int i = 0; i < n; i++) {
        strncpy(out[i], s_mount_paths[i], 31);
        out[i][31] = '\0';
    }
    return n;
}

/* Total + free bytes of the filesystem backing `path` (for `df`). 0 on success,
 * -errno otherwise. /tmp and /dev have no block accounting (-ENODEV). */
int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    if (!path || !total || !freeb) return -EINVAL;

    /* /sd (FAT) and the overlay mounts are matched first; everything else —
     * "/", "/bin", "/etc"… — is backed by the root LittleFS. */
    if (strncmp(path, DATA_MOUNT_POINT, sizeof(DATA_MOUNT_POINT) - 1) == 0) {
        size_t t = 0, u = 0;
        if (!s_data_mounted) return -ENODEV;
        if (esp_littlefs_info(DATA_PARTITION, &t, &u) != ESP_OK) return -EIO;
        *total = t;
        *freeb = (t > u) ? (uint64_t)(t - u) : 0;
        return 0;
    }
    if (strncmp(path, SD_MOUNT_POINT, sizeof(SD_MOUNT_POINT) - 1) == 0) {
        uint64_t t = 0, f = 0;
        if (esp_vfs_fat_info(SD_MOUNT_POINT, &t, &f) != ESP_OK) return -EIO;
        *total = t;
        *freeb = f;
        return 0;
    }
    if (strncmp(path, "/tmp", 4) == 0 || strncmp(path, "/dev", 4) == 0)
        return -ENODEV;

    size_t t = 0, u = 0;
    if (esp_littlefs_info(FLASH_PARTITION, &t, &u) != ESP_OK) return -EIO;
    *total = t;
    *freeb = (t > u) ? (uint64_t)(t - u) : 0;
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

esp_err_t duneos_vfs_mount_flash(void)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path              = FLASH_MOUNT_POINT,
        .partition_label        = FLASH_PARTITION,
        .format_if_mount_failed = true,
        .dont_mount             = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        /* esp_littlefs returns ESP_ERR_NOT_FOUND only when
         * esp_partition_find_first() came back NULL, i.e. the partition table
         * has no such entry — which says nothing about the contents of the
         * flash. Reporting that as corruption sends the reader looking for a
         * bad image instead of a bad table or a failed flash mmap. A genuinely
         * unreadable filesystem surfaces as an LFS error (-84 and friends),
         * and format_if_mount_failed then reformats it. */
        if (err == ESP_ERR_NOT_FOUND) {
            klog_e(TAG, "no '" FLASH_PARTITION "' partition in the partition "
                        "table — the entry is missing or could not be mapped");
        } else {
            klog_e(TAG, "'" FLASH_PARTITION "' found but LittleFS mount "
                        "failed: %s", esp_err_to_name(err));
        }
        return err;
    }

    s_flash_mounted = true;
    register_mount(FLASH_MOUNT_NAME);
    klog_i(TAG, "LittleFS mounted at " FLASH_MOUNT_NAME " (root)");
    return ESP_OK;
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

static esp_err_t duneos_vfs_mount_data(void)
{
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                 ESP_PARTITION_SUBTYPE_ANY,
                                 DATA_PARTITION) == NULL) {
        klog_w(TAG, "no '" DATA_PARTITION "' partition — /data unavailable "
                    "(re-run bspgen + reflash kernel to get one)");
        return ESP_ERR_NOT_FOUND;
    }

    esp_vfs_littlefs_conf_t conf = {
        .base_path              = DATA_MOUNT_POINT,
        .partition_label        = DATA_PARTITION,
        .format_if_mount_failed = true,
        .dont_mount             = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        klog_e(TAG, "/data mount failed: %s", esp_err_to_name(err));
        return err;
    }

    s_data_mounted = true;
    register_mount(DATA_MOUNT_POINT);
    klog_i(TAG, "LittleFS mounted at " DATA_MOUNT_POINT);
    return ESP_OK;
}

/* -------------------------------------------------------------------------
 * First-boot provisioning
 * ---------------------------------------------------------------------- */

esp_err_t duneos_vfs_provision_flash(void)
{
    if (g_duneos_blob_count == 0) return ESP_OK;

    /* Ensure /bin exists */
    struct stat st;
    if (stat(FLASH_MOUNT_POINT "/bin", &st) != 0) {
        if (mkdir(FLASH_MOUNT_POINT "/bin", 0755) != 0 && errno != EEXIST) {
            klog_w(TAG, "cannot create /bin: %d", errno);
            return ESP_FAIL;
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

    return ESP_OK;
}

/* -------------------------------------------------------------------------
 * SD card (FatFS over SPI)
 * ---------------------------------------------------------------------- */

#if DUNEOS_HAS_SD
/* USB-04: one lock for the SD card's command stream. The MSC task holds it for a
 * whole sector transfer (every command of it), device-side tasks per command, so
 * a host sector is never split by a device command. The SPI2 bus itself, shared
 * with the display and the CC1101, is arbitrated per transaction by ESP-IDF's
 * bus lock underneath (docs/dev/usb-msc-shared-spi.md). */
static osal_sem_t           s_sd_bus;
static volatile osal_task_t s_sd_bus_owner;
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

/* Installed as the host's do_transaction, which the card copies at init: every
 * SD command of FatFS, an app's open/read/write and the USB MSC sector callbacks
 * (all go through card->host) is one bounded section, never a whole action.
 * Q3: while the host owns the medium a device-side command would race its FAT
 * cache, so it is refused here too (an fd opened before the host took over);
 * FatFS folds this into EIO (the -EBUSY of Q3 is not reachable from here, see
 * docs/dev/usb-msc-shared-spi.md (d)). The check follows the lock: a task
 * already waiting when the host took over must not run its command. */
static esp_err_t sd_transaction_guarded(int slot, sdmmc_command_t *cmd)
{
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
    esp_err_t err = sdspi_host_do_transaction(slot, cmd);
    duneos_liveness_guard_leave(live);

    if (s_sd_bus && !holder) osal_sem_give(s_sd_bus);
    return err;
}

/* SETTINGS-05 mounts and unmounts /sd at run time, so the card pointer and the
 * state below change after boot. */
static uint8_t      s_sd_state = SDCTL_STATE_NO_CARD;
/* The CSD and CID of a card that answered but did not mount, for `sd info`. */
static uint64_t     s_unmountable_bytes;
static char         s_unmountable_name[SDCTL_NAME_MAX];
static bool         s_spi_bus_up;
static osal_mutex_t s_sd_mgmt;
static osal_mutex_t s_ledger_mutex;

static void ledger_lock(void)   { osal_mutex_lock(s_ledger_mutex); }
static void ledger_unlock(void) { osal_mutex_unlock(s_ledger_mutex); }

/* vfs_fat_fcntl answers F_GETFD with EINVAL on an open fd: only EBADF means closed. */
static int fd_probe_errno(int fd)
{
    return fcntl(fd, F_GETFL) == -1 ? errno : 0;
}

static esp_err_t sd_mount_sequence(bool boot);
static esp_err_t sd_spi_bus_ensure(void);

esp_err_t duneos_vfs_mount_sd(void)
{
    return sd_mount_sequence(true);
}

/* The raw bring-up: the card answers and its CSD/CID are read, no filesystem is
 * touched. The one place an sdmmc_host_t is built, so every card, mounted at boot,
 * remounted or formatted, issues its commands through sd_transaction_guarded. On a
 * failure the IDF helper has already released the sdspi device. */
static esp_err_t sd_card_bring_up(sdmmc_card_t **out)
{
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = DUNEOS_SD_SPI_HOST;
    host.do_transaction = sd_transaction_guarded;
    host.command_timeout_ms = DUNEOS_SD_CMD_TIMEOUT_MS;

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = DUNEOS_SD_CS_PIN;
    slot_cfg.host_id = DUNEOS_SD_SPI_HOST;
#if DUNEOS_SD_CD_PIN >= 0
    slot_cfg.gpio_cd = DUNEOS_SD_CD_PIN;
#endif

    sdmmc_card_t *card = malloc(sizeof *card);
    if (!card) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_vfs_fat_sdspi_sdcard_init(&host, &slot_cfg, card, NULL);
    if (err != ESP_OK) {
        free(card);
        return err;
    }
    *out = card;
    return ESP_OK;
}

static void sd_card_release(sdmmc_card_t *card)
{
    if (!card) return;
    if (card->host.flags & SDMMC_HOST_FLAG_DEINIT_ARG)
        card->host.deinit_p(card->host.slot);
    else
        card->host.deinit();
    free(card);
}

/* format_if_mount_failed stays false: a card is only ever erased by an explicit
 * FORMAT, never by a boot or a remount that could not read it. */
static void sd_mount_config(esp_vfs_fat_mount_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->format_if_mount_failed = false;
    cfg->max_files              = SD_MAX_FILES;
    cfg->allocation_unit_size   = 16 * 1024;
}

static esp_err_t sd_fs_mount(sdmmc_card_t *card)
{
    esp_vfs_fat_mount_config_t mount_cfg;
    sd_mount_config(&mount_cfg);
    return esp_vfs_fat_mount_initialized(card, SD_MOUNT_POINT, &mount_cfg);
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
    register_mount(SD_MOUNT_POINT);
    klog_i(TAG, "SD mounted at %s — %s %.1f GB",
           SD_MOUNT_POINT,
           s_card->cid.name,
           (double)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size)
               / (1024.0 * 1024.0 * 1024.0));
}

static esp_err_t sd_mount_card(bool boot)
{
    sdmmc_card_t *card = NULL;
    esp_err_t err = sd_card_bring_up(&card);
    if (err != ESP_OK) {
        s_sd_state = sd_admin_state_after_mount(SD_MOUNT_NO_CARD, boot, s_sd_state);
        klog_e(TAG, "SD mount failed: %s", esp_err_to_name(err));
        return err;
    }

    err = sd_fs_mount(card);
    if (err != ESP_OK) {
        sd_mount_outcome_t outcome = err == ESP_FAIL ? SD_MOUNT_BAD_FS : SD_MOUNT_NO_CARD;
        if (outcome == SD_MOUNT_BAD_FS) sd_remember_card(card);
        sd_card_release(card);
        s_sd_state = sd_admin_state_after_mount(outcome, boot, s_sd_state);
        klog_e(TAG, "SD mount failed: %s", esp_err_to_name(err));
        if (err == ESP_FAIL)
            klog_e(TAG, "Is a FAT-formatted SD card inserted? (sd format --yes)");
        return err;
    }

    sd_adopt_card(card);
    return ESP_OK;
}

/* Only the boot mount owns the sibling chip-selects and may give the bus back; a
 * remount finds the bus up, or brings it up, and never frees it. */
static esp_err_t sd_mount_sequence(bool boot)
{
    if (!s_sd_bus) {
        s_sd_bus = osal_sem_create_binary();
        if (s_sd_bus) osal_sem_give(s_sd_bus);
    }
    if (!s_sd_mgmt) s_sd_mgmt = osal_mutex_create();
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
            gpio_num_t pin = (gpio_num_t)sibling_cs[i];
            esp_err_t e = gpio_reset_pin(pin);
            if (e == ESP_OK)
                e = gpio_set_level(pin, 1);
            if (e == ESP_OK)
                e = gpio_set_direction(pin, GPIO_MODE_OUTPUT);
            if (e != ESP_OK)
                klog_w(TAG, "SD: cannot hold sibling CS %d high: %s",
                       sibling_cs[i], esp_err_to_name(e));
        }
    }
#endif

    esp_err_t err = sd_spi_bus_ensure();
    if (err != ESP_OK) return err;

    err = sd_mount_card(boot);
#if !DUNEOS_SD_BUS_SHARED
    if (err != ESP_OK && boot) {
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
    return err;
}

/* A failed boot mount on a bus that is ours alone gives it back, so a remount or a
 * format of an unmounted card must bring it up again before attaching the card. */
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

/* ----- SETTINGS-05: eject, remount, format, info (ADR 055) ------------------
 * None of these frees the SPI bus: on the T-Embed the display and the CC1101 are
 * attached to it, and on the CardPuter a remount would only bring it up again.
 * esp_vfs_fat_sdcard_unmount detaches the sdspi device and nothing else
 * (vfs_fat_sdmmc.c, sdspi_host_remove_device). */

static int esp_err_to_neg_errno(esp_err_t err)
{
    switch (err) {
    case ESP_OK:               return 0;
    case ESP_ERR_NO_MEM:       return -ENOMEM;
    case ESP_ERR_TIMEOUT:      return -ETIMEDOUT;
    case ESP_ERR_NOT_FOUND:    return -ENODEV;
    case ESP_ERR_INVALID_ARG:  return -EINVAL;
    default:                   return -EIO;
    }
}

static void sd_forget_card(void)
{
    s_card       = NULL;
    s_sd_mounted = false;
    s_sd_state   = SDCTL_STATE_EJECTED;
    unregister_mount(SD_MOUNT_POINT);
}

static int sd_unmount_locked(void)
{
    esp_err_t err = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
    if (err == ESP_ERR_INVALID_ARG) return -EINVAL;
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

int duneos_vfs_sd_remount(void)
{
    osal_mutex_lock(s_sd_mgmt);
    int rc = s_sd_mounted ? -EALREADY
                          : esp_err_to_neg_errno(sd_mount_sequence(false));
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
    BYTE pdrv = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED)
        return -ENOMEM;
    ff_diskio_register_sdmmc(pdrv, f->card);
    esp_vfs_fat_mount_config_t cfg;
    sd_mount_config(&cfg);
    esp_err_t err = esp_vfs_fat_format_drive(pdrv, &cfg);
    ff_diskio_unregister(pdrv);
    return esp_err_to_neg_errno(err);
}

static int sd_fmt_write_label(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    return sd_write_label(f->card, f->label);
}

static int sd_fmt_mount(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    esp_err_t err = sd_fs_mount(f->card);
    if (err != ESP_OK) return esp_err_to_neg_errno(err);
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
        esp_err_t err = esp_vfs_fat_sdcard_format(SD_MOUNT_POINT, s_card);
        rc = esp_err_to_neg_errno(err);
        uint64_t total = 0, freeb = 0;
        esp_err_t chk = err == ESP_OK
            ? esp_vfs_fat_info(SD_MOUNT_POINT, &total, &freeb) : err;
        if (err == ESP_OK && chk == ESP_ERR_INVALID_STATE) {
            /* The mount after the format failed and ESP-IDF recycled the card. */
            sd_forget_card();
            rc = -EIO;
        } else if (chk != ESP_OK) {
            if (rc == 0) rc = -EIO;
            sd_unmount_locked();
        } else if (label) {
            rc = sd_write_label(s_card, label);
        }
    }
    if (rc == 0) klog_i(TAG, "SD formatted");
    else klog_e(TAG, "SD format failed (%d)", rc);
    osal_mutex_unlock(s_sd_mgmt);
    return rc;
}

static void sd_fill_fs(sdctl_info_t *out)
{
    BYTE pdrv = ff_diskio_get_pdrv_card(s_card);
    if (pdrv == 0xff) return;
    char drv[3] = { (char)('0' + pdrv), ':', '\0' };

    FATFS *fs = NULL;
    DWORD free_clusters = 0;
    if (f_getfree(drv, &free_clusters, &fs) != FR_OK || !fs) return;

    uint64_t sector = FF_MIN_SS;
#if FF_MAX_SS != FF_MIN_SS
    sector = fs->ssize;
#endif
    out->fs_total = (uint64_t)(fs->n_fatent - 2) * fs->csize * sector;
    out->fs_free  = (uint64_t)free_clusters * fs->csize * sector;
    out->fat_type = fs->fs_type == FS_FAT12 ? 12 : fs->fs_type == FS_FAT16 ? 16
                  : fs->fs_type == FS_FAT32 ? 32 : 0;
    out->cluster_bytes = (uint32_t)((uint64_t)fs->csize * sector);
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
        if (!host) {
            sd_fill_fs(out);
            sd_fill_label(out);
        }
    } else if (s_sd_state == SDCTL_STATE_UNMOUNTABLE) {
        out->card_bytes = s_unmountable_bytes;
        memcpy(out->card_name, s_unmountable_name, SDCTL_NAME_MAX - 1);
    }
    osal_mutex_unlock(s_sd_mgmt);
}

bool duneos_vfs_sd_mounted(void)
{
    return s_sd_mounted;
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

static inline __attribute__((always_inline)) void board_info_emit(void *ctx, const char *buf, int n)
{
    write(*(int *)ctx, buf, (size_t)n);
}

#ifdef DUNEOS_HAVE_DISPLAY
static const board_info_display_t k_info_display = {
    .width      = DUNEOS_DISPLAY_WIDTH,
    .height     = DUNEOS_DISPLAY_HEIGHT,
#ifdef CONFIG_DUNEOS_DRV_FB
    .fb         = true,
#endif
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

static void write_board_info(const char *path, size_t heap_free)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;

    char buf[BOARD_INFO_BUF];
    int rc = board_info_format(&k_info_facts, (unsigned)heap_free, buf,
                               sizeof(buf), board_info_emit, &fd);
    if (rc != 0)
        klog_w(TAG, "board.info: a chunk does not fit %d B (%d)", BOARD_INFO_BUF, rc);

    close(fd);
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
#endif

esp_err_t duneos_vfs_init(void)
{
    if (s_initialized) return ESP_ERR_INVALID_STATE;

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
#else
    drv_usb_preinit();
#endif
#endif

    /* Flash is the primary storage — required for boot */
    esp_err_t err = duneos_vfs_mount_flash();
    if (err != ESP_OK) return err;

    /* Copy firmware-embedded blobs to /bin/ on first boot */
    duneos_vfs_provision_flash();

    /* /data is best-effort — old partition tables simply don't have it */
    duneos_vfs_mount_data();

#if DUNEOS_HAS_SD
    /* SD is secondary — failure is non-fatal (flash is sufficient) */
    err = duneos_vfs_mount_sd();
    if (err != ESP_OK)
        klog_w(TAG, "SD unavailable — running from root LittleFS only");
#endif

    err = duneos_vfs_mount_tmp();
    if (err != ESP_OK) return err;
    register_mount("/tmp");

    err = duneos_vfs_mount_dev();
    if (err != ESP_OK) return err;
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
    return ESP_OK;
}

esp_err_t duneos_vfs_deinit(void)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;

#if DUNEOS_HAS_SD
    if (s_sd_mounted) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
#if !DUNEOS_SD_BUS_SHARED
        spi_bus_free(DUNEOS_SD_SPI_HOST);   /* see the mount path above */
        s_spi_bus_up = false;
#endif
        s_card       = NULL;
        s_sd_mounted = false;
        s_sd_state   = SDCTL_STATE_EJECTED;
    }
#endif

    if (s_data_mounted) {
        esp_vfs_littlefs_unregister(DATA_PARTITION);
        s_data_mounted = false;
    }

    if (s_flash_mounted) {
        esp_vfs_littlefs_unregister(FLASH_PARTITION);
        s_flash_mounted = false;
    }

    s_initialized = false;
    klog_i(TAG, "VFS unmounted");
    return ESP_OK;
}
