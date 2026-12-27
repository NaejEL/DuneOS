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
#include "duneos/sd_slot.h"

#include "duneos/hal_flash.h"
#include "duneos/osal.h"
#include "duneos/vfs_fat.h"
#include "duneos/vfs_lfs.h"
#include "duneos/vfs_posix.h"
#include "board_config.h"

#ifndef DUNEOS_SD_SDMMC
#define DUNEOS_SD_SDMMC 0
#endif

#ifdef ESP_PLATFORM
#include "esp_system.h"
#endif

#include "board_info.h"
#ifdef IO_BENCH
#include "diag/io_bench.h"
#endif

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

static duneos_sd_medium_t *s_card    = NULL;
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
    for (int i = 0; i < n; i++) {
        strncpy(out[i], s_mount_paths[i], 31);
        out[i][31] = '\0';
    }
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
duneos_sd_medium_t *duneos_vfs_get_sd_card(void) { return s_card;        }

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
 * whole sector transfer (every command of it), device-side tasks for one operation
 * of the card, so a host sector is never split by a device command. The SPI bus,
 * which a display and a radio may share, has its own lock underneath
 * (hal_spi.h, docs/dev/usb-msc-shared-spi.md). */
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

/* Around the commands of the medium. A device-side command while the USB host owns the
 * medium would race its FAT cache, so it is refused (an fd opened before the host took
 * over); FatFS folds this into EIO. The check follows the lock: a task already waiting
 * when the host took over must not run its command. */
int duneos_vfs_sd_enter(void)
{
    if (!s_sd_bus || s_sd_bus_owner == osal_task_current()) return 0;
    if (osal_sem_take(s_sd_bus, DUNEOS_LIVENESS_SD_XFER_MS) != 0) return -ETIMEDOUT;
    if (host_owns_medium_now()) {
        osal_sem_give(s_sd_bus);
        if (!s_host_busy_logged) {
            s_host_busy_logged = true;
            klog_w(TAG, "SD busy: the USB host owns the medium");
        }
        return -EBUSY;
    }
    s_host_busy_logged = false;
    return 1;
}

void duneos_vfs_sd_leave(int entered)
{
    if (entered > 0) osal_sem_give(s_sd_bus);
}

/* What `sd info` says about the card's health. The first failing write of a mount is
 * also named in klog, with the status the card answered. */
static uint8_t s_csd_wp;
static bool    s_write_err;
static bool    s_write_err_logged;

void duneos_vfs_sd_write_failed(unsigned cmd, int err, uint16_t status, uint32_t arg)
{
    s_write_err = true;
    if (s_write_err_logged) return;
    s_write_err_logged = true;
    char names[96];
    klog_w(TAG, "SD write failed: cmd %u err %d, card status 0x%04x (%s), write arg 0x%x",
           cmd, err, (unsigned)status, status ? sdctl_r2_text(status, names, sizeof names) : "none",
           (unsigned)arg);
}

#ifdef SDPROBE_FAIL_CMD25
/* Board-run probe, never a shipped build (`dbt flash kernel --sd-probe`): one multi-block write is
 * refused before it reaches the card, to prove the failure reaches the caller. */
static volatile bool s_probe_fail_cmd25;
static int (*s_probe_write)(duneos_sd_medium_t *, const void *, uint64_t, uint32_t);

static int probe_write(duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count)
{
    if (count > 1 && s_probe_fail_cmd25) {
        s_probe_fail_cmd25 = false;
        klog_w(TAG, "SD probe: this CMD25 is refused on purpose, the card is not touched");
        return -ETIMEDOUT;
    }
    return s_probe_write(m, buf, lba, count);
}
#endif

/* SETTINGS-05 mounts and unmounts /sd at run time, so the card pointer and the
 * state below change after boot. */
static uint8_t      s_sd_state = SDCTL_STATE_NO_CARD;
/* From the CSD, the CID and the partition table of the last card that answered. */
static duneos_sd_card_t s_known;
static osal_spinlock_t  s_known_lock = OSAL_SPINLOCK_INIT;
static osal_mutex_t s_sd_mgmt;
static osal_mutex_t s_ledger_mutex;

static void ledger_lock(void)   { osal_mutex_lock(s_ledger_mutex); }
static void ledger_unlock(void) { osal_mutex_unlock(s_ledger_mutex); }

/* The FAT backend answers F_GETFD with EINVAL on an open fd: only EBADF means closed. */
static int fd_probe_errno(int fd)
{
    return fcntl(fd, F_GETFL) == -1 ? errno : 0;
}

static int sd_mount_sequence(bool boot);

int duneos_vfs_mount_sd(void)
{
    return sd_mount_sequence(true);
}

/* A card is only ever erased by an explicit FORMAT, never by a boot or a remount
 * that could not read it: this mount never formats. The first one also puts the
 * volume on the mount table, where it stays: an eject leaves it with no volume
 * and every path on it answers -ENOENT. 0, -ENODEV when no FAT volume mounts, or
 * another -errno. */
static int sd_fs_mount(duneos_sd_medium_t *card)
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

static uint64_t sd_bytes(const duneos_sd_medium_t *card)
{
    return card->sectors * card->sector_size;
}

static void sd_know(const duneos_sd_card_t *card)
{
    osal_critical_enter(&s_known_lock);
    s_known = *card;
    osal_critical_exit(&s_known_lock);
}

bool duneos_vfs_sd_card(duneos_sd_card_t *out)
{
    osal_critical_enter(&s_known_lock);
    *out = s_known;
    osal_critical_exit(&s_known_lock);
    return out->bytes != 0;
}

static uint64_t sd_part_bytes(duneos_sd_medium_t *card)
{
    uint32_t sectors = 0;
    uint8_t *sec = card->sector_size == 512 ? osal_mem_alloc(512, OSAL_MEM_DMA) : NULL;
    if (sec && card->read(card, sec, 0, 1) == 0) sectors = sd_admin_mbr_first_sectors(sec);
    if (sec) osal_mem_free(sec);
    return sectors ? (uint64_t)sectors * 512u : sd_bytes(card);
}

static void sd_remember_card(duneos_sd_medium_t *card)
{
    s_csd_wp = card->write_protect;
    duneos_sd_card_t known = {
        .bytes      = sd_bytes(card),
        .part_bytes = sd_part_bytes(card),
        .ro         = (card->write_protect & (SDCTL_HEALTH_WP_PERM | SDCTL_HEALTH_WP_TEMP)) != 0,
    };
    _Static_assert(sizeof(known.name) == SDCTL_NAME_MAX, "one size for the card's name");
    memcpy(known.name, card->name, SDCTL_NAME_MAX - 1);
    sd_know(&known);
}

static void sd_adopt_card(duneos_sd_medium_t *card)
{
    s_card       = card;
    s_sd_mounted = true;
    s_sd_state   = SDCTL_STATE_MOUNTED;
    s_write_err        = false;
    s_write_err_logged = false;
    sd_remember_card(card);
#ifdef SDPROBE_FAIL_CMD25
    if (card->write != probe_write) {
        s_probe_write = card->write;
        card->write   = probe_write;
    }
#endif
    register_mount(SD_MOUNT_POINT);
    klog_i(TAG, "SD mounted at %s — %s %.1f GB%s, %d-bit, %u kHz", SD_MOUNT_POINT, card->name,
           (double)sd_bytes(card) / (1024.0 * 1024.0 * 1024.0), s_known.ro ? " (ro)" : "", card->lines,
           (unsigned)card->khz);
}

/* A volume that would not mount is -EIO to the callers, as it always was; the
 * rest is the driver's own -errno. */
static int sd_fs_mount_errno(int rc)
{
    return rc == -ENODEV ? -EIO : rc;
}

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
    duneos_sd_medium_t *card = NULL;
    int err = duneos_sd_slot_open(boot && esp_reset_reason() == ESP_RST_POWERON, &card);
    if (err != 0) {
        s_sd_state = sd_admin_state_after_mount(SD_MOUNT_NO_CARD, boot, s_sd_state);
        sd_know(&(duneos_sd_card_t){ 0 });
        if (!duneos_sd_slot_empty()) klog_e(TAG, "SD mount failed: %d", err);
        return err;
    }

    int rc = sd_fs_mount(card);
    if (rc != 0) {
        sd_mount_outcome_t outcome = rc == -ENODEV ? SD_MOUNT_BAD_FS : SD_MOUNT_NO_CARD;
        if (outcome == SD_MOUNT_BAD_FS) sd_remember_card(card);
        duneos_sd_slot_close(card);
        s_sd_state = sd_admin_state_after_mount(outcome, boot, s_sd_state);
        klog_e(TAG, "SD mount failed: %d", rc);
        if (rc == -ENODEV)
            klog_e(TAG, "Is a FAT-formatted SD card inserted? (mkfs.vfat /dev/mmcblk0p1)");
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

    int err = duneos_sd_slot_bus_up();
    if (err != 0) return err;

    err = sd_mount_card(boot);
#if !DUNEOS_SD_BUS_SHARED
    /* A failed boot mount gives back a bus nobody else uses; a remount or a format brings it
     * up again before attaching the card. A shared one stays, with the card's chip select
     * held high beside its neighbours'. */
    if (err != 0 && boot) duneos_sd_slot_bus_down();
#endif
    return err;
}

/* ----- SETTINGS-05: eject, remount, format, info (ADR 055) ------------------
 * None of these frees the bus: on the T-Embed the display and the CC1101 are
 * attached to it, and on the CardPuter a remount would only bring it up again. */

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
    duneos_sd_slot_close(s_card);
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
    bool gone = s_sd_mounted && s_card && s_card->status(s_card) != 0;
    osal_mutex_unlock(s_sd_mgmt);
    return gone;
}
#endif

int duneos_vfs_sd_remount(void)
{
    osal_mutex_lock(s_sd_mgmt);
#if DUNEOS_SD_SDMMC
    if (s_sd_mounted && s_card && s_card->status(s_card) != 0)
        sd_unmount_locked();
#endif
    int rc = s_sd_mounted ? -EALREADY : sd_mount_sequence(false);
    osal_mutex_unlock(s_sd_mgmt);
    return rc;
}

/* BS_VolLab of the fresh volume, on the raw card: the boot sector sits at LBA 0, or
 * behind the MBR f_mkfs writes. FF_USE_LABEL is off, so f_setlabel is not there. */
static int sd_write_label(duneos_sd_medium_t *card, const char *label)
{
    if (!label) return 0;
    if (card->sector_size != 512) return -ENOTSUP;
    uint8_t *sec = osal_mem_alloc(512, OSAL_MEM_DMA);
    if (!sec) return -ENOMEM;
    int rc = -ENOENT;
    uint32_t lba = 0;
    for (int hop = 0; hop < 2; hop++) {
        if (card->read(card, sec, lba, 1) != 0) { rc = -EIO; break; }
        rc = sd_admin_boot_label_set(sec, label);
        if (rc == 0) {
            if (card->write(card, sec, lba, 1) != 0) rc = -EIO;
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
 * on a drive number of its own and mounted; the bus is never freed. */
typedef struct {
    duneos_sd_medium_t *card;
    const char         *label;
} sd_format_ctx_t;

static int sd_fmt_bring_up(void *ctx)
{
    sd_format_ctx_t *f = ctx;
    int rc = duneos_sd_slot_bus_up();
    if (rc == 0) rc = duneos_sd_slot_open(false, &f->card);
    if (rc == 0) {
        sd_remember_card(f->card);
        return 0;
    }
    return rc == -ENOMEM || rc == -ETIMEDOUT || rc == -EBUSY ? rc : -ENODEV;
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
    duneos_sd_slot_close(f->card);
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
        if (rc == 0) sd_remember_card(s_card);      /* a new partition table */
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
    if (s_card->sector_size != 512) return;
    uint8_t *sec = osal_mem_alloc(512, OSAL_MEM_DMA);
    if (!sec) return;
    uint32_t lba = 0;
    for (int hop = 0; hop < 2; hop++) {
        if (s_card->read(s_card, sec, lba, 1) != 0) break;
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
        out->card_bytes = sd_bytes(s_card);
        memcpy(out->card_name, s_card->name, SDCTL_NAME_MAX - 1);
        out->health = s_csd_wp | (s_write_err ? SDCTL_HEALTH_WRITE_ERR : 0);
        if (!host) {
            sd_fill_fs(out);
            sd_fill_label(out);
        }
    } else if (s_sd_state == SDCTL_STATE_UNMOUNTABLE) {
        out->card_bytes = s_known.bytes;
        memcpy(out->card_name, s_known.name, SDCTL_NAME_MAX - 1);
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
        if (duneos_sd_slot_empty())
            klog_i(TAG, "no SD card — running from root LittleFS only");
        else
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
#ifdef IO_BENCH
    duneos_io_bench();
#endif
    return 0;
}

int duneos_vfs_deinit(void)
{
    if (!s_initialized) return -EINVAL;

#if DUNEOS_HAS_SD
    if (s_sd_mounted) {
        duneos_fat_unmount(s_fat);
        duneos_sd_slot_close(s_card);
#if !DUNEOS_SD_BUS_SHARED
        duneos_sd_slot_bus_down();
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
