#include "duneos/sd_admin.h"
#include "duneos/sd_ioctl.h"

#include <errno.h>
#include <string.h>

#define FD_MAX   128
#define DIR_MAX  64

static void  (*s_lock)(void);
static void  (*s_unlock)(void);
static int   (*s_fd_probe)(int fd);
static bool  (*s_mtp_session)(void);

static uint32_t    s_fd_bits[FD_MAX / 32];
static const void *s_dirs[DIR_MAX];
static uint32_t    s_dir_overflow;
static uint32_t    s_counted;     /* fds and directories marked above          */
static uint32_t    s_pending;     /* opens and closes in flight, loader holds  */
static bool        s_op;

static void lock(void)   { if (s_lock) s_lock(); }
static void unlock(void) { if (s_unlock) s_unlock(); }

void sd_admin_set_lock(void (*l)(void), void (*u)(void))
{
    s_lock = l;
    s_unlock = u;
}

void sd_admin_set_fd_probe(int (*probe_errno)(int fd)) { s_fd_probe = probe_errno; }
void sd_admin_set_mtp_probe(bool (*session_open)(void)) { s_mtp_session = session_open; }

int sd_admin_decide(sd_admin_op_t op, const sd_admin_state_t *st)
{
    if (op != SD_ADMIN_EJECT && op != SD_ADMIN_REMOUNT && op != SD_ADMIN_FORMAT)
        return -EINVAL;
    if (!st->permitted) return -EACCES;
    if (op == SD_ADMIN_EJECT && !st->mounted) return -ENODEV;
    if (op == SD_ADMIN_REMOUNT && st->mounted) return -EALREADY;
    if (st->msc_registered || st->msc_host_owns) return -EBUSY;
    if (st->mtp_session) return -EBUSY;
    if (st->open_count > 0) return -EBUSY;
    if (st->op_in_progress) return -EBUSY;
    return 0;
}

bool sd_admin_path_on_sd(const char *path)
{
    return path && path[0] == '/' && path[1] == 's' && path[2] == 'd' &&
           (path[3] == '\0' || path[3] == '/');
}

static bool bit_get(int fd)
{
    return (s_fd_bits[fd / 32] >> (fd % 32)) & 1u;
}

static void bit_set(int fd)   { s_fd_bits[fd / 32] |= 1u << (fd % 32); }
static void bit_clear(int fd) { s_fd_bits[fd / 32] &= ~(1u << (fd % 32)); }

static bool fd_in_range(int fd) { return fd >= 0 && fd < FD_MAX; }

int sd_admin_hold(const char *path)
{
    if (!sd_admin_path_on_sd(path)) return 0;
    lock();
    int r;
    if (s_op) {
        r = -EBUSY;
    } else {
        s_pending++;
        r = 1;
    }
    unlock();
    return r;
}

void sd_admin_release(int held)
{
    if (held <= 0) return;
    lock();
    if (s_pending > 0) s_pending--;
    unlock();
}

int sd_admin_fd_bind(int held, int fd)
{
    int r = 0;
    lock();
    if (held > 0 && s_pending > 0) s_pending--;
    if (fd >= 0 && fd_in_range(fd)) {
        if (held > 0) {
            if (!bit_get(fd)) {
                bit_set(fd);
                s_counted++;
            }
        } else if (bit_get(fd)) {
            bit_clear(fd);
            s_counted--;
        }
    } else if (fd >= 0 && held > 0) {
        r = -EMFILE;
    }
    unlock();
    return r;
}

int sd_admin_dir_bind(int held, const void *dir)
{
    if (held <= 0) return 0;
    int r = 0;
    lock();
    if (s_pending > 0) s_pending--;
    if (dir) {
        int free_slot = -1;
        for (int i = 0; i < DIR_MAX; i++) {
            if (s_dirs[i] == dir) { free_slot = -2; break; }
            if (!s_dirs[i] && free_slot < 0) free_slot = i;
        }
        if (free_slot >= 0) {
            s_dirs[free_slot] = dir;
            s_counted++;
        } else if (free_slot == -1) {
            s_dir_overflow++;
            s_counted++;
        }
    }
    unlock();
    return r;
}

bool sd_admin_fd_on_sd(int fd)
{
    return fd_in_range(fd) && bit_get(fd);
}

int sd_admin_fd_unbind(int fd)
{
    if (!fd_in_range(fd)) return 0;
    int r = 0;
    lock();
    if (bit_get(fd)) {
        bit_clear(fd);
        s_counted--;
        s_pending++;
        r = 1;
    }
    unlock();
    return r;
}

int sd_admin_dir_unbind(const void *dir)
{
    if (!dir) return 0;
    int r = 0;
    lock();
    for (int i = 0; i < DIR_MAX; i++) {
        if (s_dirs[i] == dir) {
            s_dirs[i] = NULL;
            s_counted--;
            s_pending++;
            r = 1;
            break;
        }
    }
    /* A handle that is in no slot is an overflowed one, or a handle off /sd: the
     * overflow count is released first, which can only err toward an early release
     * while more than DIR_MAX directories are open at once. */
    if (!r && s_dir_overflow > 0) {
        s_dir_overflow--;
        s_counted--;
        s_pending++;
        r = 1;
    }
    unlock();
    return r;
}

int sd_admin_fd_dup(int oldfd, int newfd)
{
    if (!fd_in_range(oldfd)) return 0;
    int r = 0;
    lock();
    if (bit_get(oldfd)) {
        if (!fd_in_range(newfd)) {
            r = -EMFILE;
        } else if (!bit_get(newfd)) {
            bit_set(newfd);
            s_counted++;
        }
    } else if (fd_in_range(newfd) && bit_get(newfd)) {
        bit_clear(newfd);
        s_counted--;
    }
    unlock();
    return r;
}

static void reclaim_closed_fds(void)
{
    if (!s_fd_probe) return;
    for (int fd = 0; fd < FD_MAX; fd++) {
        if (bit_get(fd) && s_fd_probe(fd) == EBADF) {
            bit_clear(fd);
            s_counted--;
        }
    }
}

uint32_t sd_admin_open_count(void)
{
    lock();
    reclaim_closed_fds();
    uint32_t n = s_counted + s_pending;
    unlock();
    return n;
}

bool sd_admin_mtp_session(void)
{
    lock();
    bool r = s_mtp_session && s_mtp_session();
    unlock();
    return r;
}

int sd_admin_begin(sd_admin_op_t op, sd_admin_state_t *st)
{
    lock();
    reclaim_closed_fds();
    st->open_count = s_counted + s_pending;
    st->mtp_session = s_mtp_session && s_mtp_session();
    st->op_in_progress = s_op;
    int rc = sd_admin_decide(op, st);
    if (rc == 0) s_op = true;
    unlock();
    return rc;
}

void sd_admin_end(void)
{
    lock();
    s_op = false;
    unlock();
}

bool sd_admin_busy(void)
{
    lock();
    bool r = s_op;
    unlock();
    return r;
}

void sd_admin_reset(void)
{
    memset(s_fd_bits, 0, sizeof s_fd_bits);
    memset(s_dirs, 0, sizeof s_dirs);
    s_dir_overflow = 0;
    s_counted = 0;
    s_pending = 0;
    s_op = false;
}

static unsigned rd16(const uint8_t *p) { return (unsigned)(p[0] | (p[1] << 8)); }

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool looks_like_bpb(const uint8_t *sec)
{
    unsigned bps = rd16(sec + 11);
    unsigned spc = sec[13];
    unsigned fats = sec[16];
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return false;
    if (spc == 0 || (spc & (spc - 1)) != 0) return false;
    return fats == 1 || fats == 2;
}

static bool boot_label_field(const uint8_t *sec, bool *sig_ok, const uint8_t **lab)
{
    if (sec[510] != 0x55 || sec[511] != 0xAA || !looks_like_bpb(sec))
        return false;
    bool fat32 = rd16(sec + 22) == 0;
    *sig_ok = sec[fat32 ? 66 : 38] == 0x29;
    *lab = sec + (fat32 ? 71 : 43);
    return true;
}

int sd_admin_boot_label(const uint8_t *sec, char out[12])
{
    out[0] = '\0';
    bool sig_ok;
    const uint8_t *lab;
    if (!boot_label_field(sec, &sig_ok, &lab)) return -ENOENT;
    if (!sig_ok) return 0;

    int n = 11;
    while (n > 0 && lab[n - 1] == ' ') n--;
    for (int i = 0; i < n; i++)
        out[i] = (lab[i] >= 0x20 && lab[i] <= 0x7E) ? (char)lab[i] : '?';
    out[n] = '\0';
    if (strcmp(out, "NO NAME") == 0) out[0] = '\0';
    return 0;
}

int sd_admin_label_normalize(const char *label, char out[12])
{
    out[0] = '\0';
    if (!label) return -EINVAL;
    size_t n = strlen(label);
    /* A trailing space is trimmed by the reader, so it could never round-trip. */
    if (n < 1 || n > 11 || label[n - 1] == ' ') return -EINVAL;
    for (size_t i = 0; i < n; i++) {
        char c = label[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-';
        if (!ok) return -EINVAL;
        out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    out[n] = '\0';
    return 0;
}

int sd_admin_boot_label_set(uint8_t *sec, const char *label)
{
    char norm[12];
    int rc = sd_admin_label_normalize(label, norm);
    if (rc != 0) return rc;

    bool sig_ok;
    const uint8_t *lab;
    if (!boot_label_field(sec, &sig_ok, &lab) || !sig_ok) return -ENOENT;
    uint8_t *dst = sec + (lab - sec);
    size_t n = strlen(norm);
    for (size_t i = 0; i < 11; i++)
        dst[i] = i < n ? (uint8_t)norm[i] : (uint8_t)' ';
    return 0;
}

uint32_t sd_admin_mbr_first_lba(const uint8_t *sec)
{
    if (sec[510] != 0x55 || sec[511] != 0xAA || looks_like_bpb(sec)) return 0;
    if (sec[446 + 4] == 0) return 0;
    return rd32(sec + 446 + 8);
}

uint32_t sd_admin_mbr_first_sectors(const uint8_t *sec)
{
    return sd_admin_mbr_first_lba(sec) ? rd32(sec + 446 + 12) : 0;
}

uint8_t sd_admin_state_after_mount(sd_mount_outcome_t outcome, bool boot, uint8_t prior)
{
    switch (outcome) {
    case SD_MOUNT_OK:     return SDCTL_STATE_MOUNTED;
    case SD_MOUNT_BAD_FS: return SDCTL_STATE_UNMOUNTABLE;
    case SD_MOUNT_NO_CARD:
    default:
        return boot ? SDCTL_STATE_NO_CARD : prior;
    }
}

int sd_admin_format_unmounted(const sd_format_ops_t *ops, void *ctx, uint8_t *state)
{
    int rc = ops->bring_up(ctx);
    if (rc < 0) return rc;

    rc = ops->mkfs(ctx);
    if (rc < 0) {
        ops->release(ctx);
        *state = SDCTL_STATE_UNMOUNTABLE;
        return rc;
    }

    int label_rc = ops->write_label ? ops->write_label(ctx) : 0;

    rc = ops->mount(ctx);
    if (rc < 0) {
        ops->release(ctx);
        *state = SDCTL_STATE_UNMOUNTABLE;
        return rc;
    }
    *state = SDCTL_STATE_MOUNTED;
    return label_rc < 0 ? label_rc : 0;
}
