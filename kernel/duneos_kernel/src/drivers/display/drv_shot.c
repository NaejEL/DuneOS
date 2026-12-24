#include "board_config.h"

#if DUNEOS_HAS_SD && defined(DUNEOS_HAVE_DISPLAY)

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/shot_ioctl.h"
#include "duneos/supervisor.h"

#include "drv_fb_st7789.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ADR 061: the kernel writes here on behalf of an FB holder, never anywhere else. */
#define SHOT_DIR      "/sd/shots"
#define SHOT_MIRROR   SHOT_DIR "/.mirror"
#define SHOT_DIR_LEN  (sizeof(SHOT_DIR))
#define SHOT_IO_CHUNK 256u
#define SHOT_FB_IO_CHUNK 4096u
#define SHOT_FILE_MODE 0644
#define SHOT_DIR_MODE  0777

static const char *TAG = "duneos/shot0";

/* Linked only where /dev/fb0 exists (PSRAM boards); elsewhere the mirror is used. */
extern bool drv_fb_st7789_present(void) __attribute__((weak));
extern int  drv_fb_st7789_capture(void *dst, size_t len) __attribute__((weak));

typedef struct {
    shot_area_t area;
    uint32_t    done;
} shot_priv_t;

_Static_assert(sizeof(shot_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "shot_priv_t too large");

static osal_mutex_t s_lock;
static int          s_mirror = -1;
static bool         s_armed;
static volatile uint32_t s_last_write_ms;
static volatile uint32_t s_armed_ms;

static uint32_t frame_bytes(void)
{
    return (uint32_t)DUNEOS_DISPLAY_WIDTH * DUNEOS_DISPLAY_HEIGHT * 2u;
}

static int write_all(int fd, const uint8_t *buf, size_t len)
{
    while (len) {
        ssize_t n = write(fd, buf, len);
        if (n <= 0) return -(errno ? errno : EIO);
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int ensure_dir(void)
{
    if (mkdir(SHOT_DIR, SHOT_DIR_MODE) != 0 && errno != EEXIST) return -errno;
    return 0;
}

static void mirror_close(void)
{
    if (s_mirror >= 0) close(s_mirror);
    s_mirror = -1;
    unlink(SHOT_MIRROR);
}

static bool fb_present(void)
{
    return drv_fb_st7789_present && drv_fb_st7789_present();
}

static int mirror_open(void)
{
    int rc = ensure_dir();
    if (rc != 0) return rc;
    int fd = open(SHOT_MIRROR, O_RDWR | O_CREAT | O_TRUNC, SHOT_FILE_MODE);
    if (fd < 0) return -errno;

    uint8_t buf[SHOT_IO_CHUNK];
    shot_header_encode(buf, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, SHOT_FLAG_MIRROR);
    rc = write_all(fd, buf, SHOT_HEADER_SIZE);
    memset(buf, 0, sizeof(buf));
    for (uint32_t left = frame_bytes(); rc == 0 && left;) {
        size_t n = left < sizeof(buf) ? left : sizeof(buf);
        rc = write_all(fd, buf, n);
        left -= (uint32_t)n;
    }
    if (rc != 0) {
        close(fd);
        unlink(SHOT_MIRROR);
        return rc;
    }
    s_mirror = fd;
    return 0;
}

static int shot_arm(void)
{
    shot_arm_action_t act = shot_arm_action(s_armed, fb_present());
    if (act == SHOT_ARM_NOOP) return 0;
    if (act == SHOT_ARM_RESET) {
        s_armed = false;
        mirror_close();
    }
    int rc = mirror_open();
    if (rc != 0) {
        klog_w(TAG, "arm failed: %d", rc);
        return rc;
    }
    s_armed = true;
    s_armed_ms = osal_uptime_ms();
    return 0;
}

static int shot_off(void)
{
    s_armed = false;
    mirror_close();
    return 0;
}

static int next_index(const char *stem, unsigned *out)
{
    uint32_t used[SHOT_USED_WORDS] = { 0 };
    DIR *d = opendir(SHOT_DIR);
    if (!d) return -errno;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        shot_mark_name(used, stem, e->d_name);
    closedir(d);
    *out = shot_first_free(used);
    return *out ? 0 : -ENOSPC;
}

static int fill_from_fb(int out, const uint8_t *frame)
{
    uint8_t hdr[SHOT_HEADER_SIZE];
    shot_header_encode(hdr, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, 0);
    int rc = write_all(out, hdr, SHOT_HEADER_SIZE);
    for (size_t off = 0; rc == 0 && off < frame_bytes();) {
        size_t n = frame_bytes() - off;
        if (n > SHOT_FB_IO_CHUNK) n = SHOT_FB_IO_CHUNK;
        rc = write_all(out, frame + off, n);
        off += n;
    }
    return rc;
}

static int fill_from_mirror(int out)
{
    if (!s_armed || s_mirror < 0) return -ENODATA;
    if (lseek(s_mirror, 0, SEEK_SET) < 0) return -errno;
    uint8_t buf[SHOT_IO_CHUNK];
    for (;;) {
        ssize_t n = read(s_mirror, buf, sizeof(buf));
        if (n < 0) return -errno;
        if (n == 0) return 0;
        int rc = write_all(out, buf, (size_t)n);
        if (rc != 0) return rc;
    }
}

static bool arm_expired(void)
{
    return s_armed && shot_arm_expired(osal_uptime_ms() - s_armed_ms);
}

/* Under s_lock, inside an io section. */
static void disarm_if_expired(void)
{
    if (!arm_expired()) return;
    klog_w(TAG, "armed for %u s with no capture: disarmed", (unsigned)(SHOT_ARM_TIMEOUT_MS / 1000u));
    shot_off();
}

static int shot_take(shot_take_t *t)
{
    /* copied before validation: the caller's buffer can change under us */
    char stem[SHOT_STEM_MAX + 1];
    memcpy(stem, t->stem, sizeof(stem));
    if (!shot_stem_field_valid(stem)) return -EINVAL;
    bool from_fb = fb_present();
    if (!from_fb && (!s_armed || s_mirror < 0)) return -ENODATA;

    uint8_t *frame = NULL;
    int rc = 0;
    if (from_fb) {
        frame = osal_mem_alloc(frame_bytes(), OSAL_MEM_EXTERNAL);
        if (!frame) return -ENOMEM;
        rc = drv_fb_st7789_capture(frame, frame_bytes());
    }

    unsigned n = 0;
    if (rc == 0) rc = ensure_dir();
    if (rc == 0) rc = next_index(stem, &n);
    if (rc != 0) { osal_mem_free(frame); return rc; }

    char path[SHOT_PATH_MAX];
    memcpy(path, SHOT_DIR "/", SHOT_DIR_LEN);
    shot_format_name(path + SHOT_DIR_LEN, sizeof(path) - SHOT_DIR_LEN, stem, n);
    int out = open(path, O_WRONLY | O_CREAT | O_EXCL, SHOT_FILE_MODE);
    if (out < 0) { osal_mem_free(frame); return -errno; }

    rc = from_fb ? fill_from_fb(out, frame) : fill_from_mirror(out);
    close(out);
    osal_mem_free(frame);
    if (rc != 0) {
        unlink(path);
        return rc;
    }
    memcpy(t->path, path, sizeof(path));
    if (!from_fb) shot_off();
    return 0;
}

static int fail(int rc)
{
    errno = -rc;
    return -1;
}

/* Outside the io section and the lock: the drawing app needs both to finish. */
static void wait_quiet(void)
{
    uint32_t start = osal_uptime_ms();
    for (;;) {
        uint32_t now = osal_uptime_ms();
        if (shot_quiet_done(now - s_last_write_ms, now - start)) return;
        osal_delay_ms(50);
        duneos_supervisor_stop_point();
    }
}

static int shot_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    shot_priv_t *p = (shot_priv_t *)fd->priv;
    int rc;

    switch (cmd) {
    case SHOT_ARM:
        duneos_supervisor_io_enter();
        osal_mutex_lock(s_lock);
        rc = shot_arm();
        osal_mutex_unlock(s_lock);
        duneos_supervisor_io_leave();
        return rc ? fail(rc) : 0;
    case SHOT_OFF:
        duneos_supervisor_io_enter();
        osal_mutex_lock(s_lock);
        rc = shot_off();
        osal_mutex_unlock(s_lock);
        duneos_supervisor_io_leave();
        return rc ? fail(rc) : 0;
    case SHOT_GET_STATE:
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(uint32_t))) return fail(-EFAULT);
        if (arm_expired()) {
            duneos_supervisor_io_enter();
            osal_mutex_lock(s_lock);
            disarm_if_expired();
            osal_mutex_unlock(s_lock);
            duneos_supervisor_io_leave();
        }
        *(uint32_t *)arg = s_armed ? 1u : 0u;
        return 0;
    case SHOT_SET_AREA: {
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(shot_area_t))) return fail(-EFAULT);
        const shot_area_t *a = arg;
        if (a->w == 0 || a->h == 0 ||
            (uint32_t)a->x + a->w > DUNEOS_DISPLAY_WIDTH ||
            (uint32_t)a->y + a->h > DUNEOS_DISPLAY_HEIGHT)
            return fail(-EINVAL);
        p->area = *a;
        p->done = 0;
        return 0;
    }
    case SHOT_TAKE:
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(shot_take_t))) return fail(-EFAULT);
        if (s_armed) wait_quiet();
        duneos_supervisor_io_enter();
        osal_mutex_lock(s_lock);
        rc = shot_take(arg);
        osal_mutex_unlock(s_lock);
        duneos_supervisor_io_leave();
        return rc ? fail(rc) : 0;
    default:
        return fail(-ENOTTY);
    }
}

static int mirror_rows(shot_priv_t *p, const uint8_t *src, size_t len)
{
    while (len) {
        if (duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue()) return -EINTR;
        uint32_t at, n;
        shot_mirror_run(DUNEOS_DISPLAY_WIDTH, p->area.x, p->area.y, p->area.w,
                        p->done, (uint32_t)len, &at, &n);
        if (lseek(s_mirror, (off_t)at, SEEK_SET) < 0) return -errno;
        int rc = write_all(s_mirror, src, n);
        if (rc != 0) return rc;
        src += n;
        len -= n;
        p->done += n;
    }
    return 0;
}

static ssize_t shot_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    shot_priv_t *p = (shot_priv_t *)fd->priv;
    uint32_t total = (uint32_t)p->area.w * p->area.h * 2u;

    if (total == 0 || p->done >= total) return fail(-EINVAL);
    if (len > total - p->done) len = total - p->done;

    duneos_supervisor_io_enter();
    osal_mutex_lock(s_lock);
    int rc = 0;
    disarm_if_expired();
    if (s_armed && s_mirror >= 0)
        rc = mirror_rows(p, buf, len);
    else
        p->done += (uint32_t)len;
    s_last_write_ms = osal_uptime_ms();
    osal_mutex_unlock(s_lock);
    duneos_supervisor_io_leave();
    return rc ? fail(rc) : (ssize_t)len;
}

static int shot_init(void)
{
    s_lock = osal_mutex_create();
    return s_lock ? 0 : -1;
}

static const duneos_dev_driver_t s_drv_shot = {
    .name  = "shot0",
    .init  = shot_init,
    .write = shot_write,
    .ioctl = shot_ioctl,
};

void drv_shot_register(void)
{
    duneos_dev_register(&s_drv_shot);
}

DUNEOS_DRIVER_REGISTER(8, drv_shot_register);

#endif
