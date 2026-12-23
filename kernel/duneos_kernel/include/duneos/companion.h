#pragma once

#include <stdint.h>

/*
 * DuneOS companion chips — /dev/companion<N> (ADR 076).
 *
 * A board names the chips beside its main one whose firmware DuneOS ships (board.yaml
 * `companions:`, one node per entry, in declaration order). The kernel owns the transport and
 * the facts; the policy of an update (which image, whether to apply it, what to refuse) is
 * userspace's: apps/system/bin/companion.
 *
 *   int fd = open("/dev/companion0", O_RDWR);      // FIRMWARE permission
 *   companion_info_t info;
 *   ioctl(fd, COMPANION_GET_INFO, &info);
 *   ioctl(fd, COMPANION_UPDATE_BEGIN, &size);      // uint32_t: the image size in bytes
 *   write(fd, chunk, n);                           // n <= COMPANION_CHUNK_MAX per call
 *   ioctl(fd, COMPANION_UPDATE_END, 0);            // the whole image was written
 *   ioctl(fd, COMPANION_UPDATE_ACTIVATE, 0);       // a no-op below 2.6.0 (END already switched)
 *   close(fd);
 *
 * A read-only open reads the facts and may be shared; an open with write access is the one
 * updating opener (a second gets EBUSY), and closing it aborts an update left half done.
 * Every call is 0, or -1 with errno: EINVAL (out of order), EBUSY, EFBIG (more than the size
 * given to BEGIN), ETIMEDOUT (the companion did not answer within its budget), EIO, ENODEV.
 */

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

#define COMPANION_GET_INFO         0x01  /* arg: companion_info_t*                  */
#define COMPANION_UPDATE_BEGIN     0x02  /* arg: uint32_t* image size in bytes      */
#define COMPANION_UPDATE_END       0x03  /* arg: unused                             */
#define COMPANION_UPDATE_ACTIVATE  0x04  /* arg: unused                             */
#define COMPANION_UPDATE_ABORT     0x05  /* arg: unused                             */
#define COMPANION_RESET            0x06  /* arg: unused: pulse the chip's reset      */
#define COMPANION_NOTE             0x07  /* arg: NUL-terminated text, logged by the kernel */

/* The largest write() the node takes in one call; a longer one is a short write. */
#define COMPANION_CHUNK_MAX        1500u

/* The longest COMPANION_NOTE text, NUL included. */
#define COMPANION_NOTE_MAX         160

#define COMPANION_NAME_MAX         24
#define COMPANION_VERSION_MAX      16

/* companion_info_t.state */
#define COMPANION_STATE_IDLE       0
#define COMPANION_STATE_WRITING    1   /* BEGIN done, the image is being written   */
#define COMPANION_STATE_WRITTEN    2   /* END done: the chip holds a valid image   */
#define COMPANION_STATE_ACTIVATED  3

/* companion_info_t.recovery: what a failed update leaves behind. */
#define COMPANION_RECOVERY_NONE       0
#define COMPANION_RECOVERY_PHYSICAL   1
#define COMPANION_RECOVERY_AUTOMATIC  2

/* companion_info_t.verdict: the running version against the pinned one. */
#define COMPANION_VERDICT_MATCH             0
#define COMPANION_VERDICT_UPDATE_AVAILABLE  1
#define COMPANION_VERDICT_NEWER_THAN_PINNED 2
#define COMPANION_VERDICT_UNREADABLE        3

/* An update to a slave below this activates itself at END (there is no activate RPC). */
#define COMPANION_ACTIVATE_MIN_MAJOR 2
#define COMPANION_ACTIVATE_MIN_MINOR 6

typedef struct companion_info {
    char     id[COMPANION_NAME_MAX];       /* board.yaml companions[].id               */
    char     chip[COMPANION_NAME_MAX];
    char     role[COMPANION_NAME_MAX];
    char     backend[COMPANION_NAME_MAX];
    char     image[COMPANION_NAME_MAX * 2]; /* the catalogue image the board pins      */
    char     pinned[COMPANION_VERSION_MAX];
    char     running[COMPANION_VERSION_MAX]; /* "" when unreadable                    */
    uint32_t max_size;                     /* the slot an image must fit, in bytes     */
    uint32_t written;                      /* bytes taken since BEGIN                  */
    uint32_t size;                         /* the size BEGIN announced                 */
    uint8_t  state;                        /* COMPANION_STATE_*                        */
    uint8_t  recovery;                     /* COMPANION_RECOVERY_*                     */
    uint8_t  verdict;                      /* COMPANION_VERDICT_*                      */
    uint8_t  running_valid;                /* 1 when `running` was read from the chip  */
} companion_info_t;

/* ---- versions, shared by the driver, the boot log and fwupd (pure) ---------------------- */

typedef struct companion_version {
    uint16_t major, minor, patch;
} companion_version_t;

/* "X.Y.Z" with three decimal fields and nothing after: 0 or -1. */
static inline int companion_version_parse(const char *s, companion_version_t *out)
{
    unsigned long f[3] = {0, 0, 0};
    if (!s) return -1;
    for (int i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9') return -1;
        unsigned long v = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (unsigned long)(*s - '0');
            if (v > 0xffff) return -1;
            s++;
        }
        f[i] = v;
        if (i < 2) {
            if (*s != '.') return -1;
            s++;
        }
    }
    if (*s != '\0') return -1;
    out->major = (uint16_t)f[0];
    out->minor = (uint16_t)f[1];
    out->patch = (uint16_t)f[2];
    return 0;
}

/* "X.Y.Z" into `out`, which holds at least COMPANION_VERSION_MAX bytes. */
static inline void companion_version_format(const companion_version_t *v, char *out)
{
    unsigned parts[3] = { v->major, v->minor, v->patch };
    for (int i = 0; i < 3; i++) {
        char tmp[6];
        int n = 0;
        unsigned x = parts[i];
        do { tmp[n++] = (char)('0' + x % 10); x /= 10; } while (x);
        while (n) *out++ = tmp[--n];
        if (i < 2) *out++ = '.';
    }
    *out = '\0';
}

static inline int companion_version_cmp(const companion_version_t *a, const companion_version_t *b)
{
    if (a->major != b->major) return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
    return 0;
}

/* The verdict of a running version (`running_valid` false: unreadable) against a pinned one. */
static inline uint8_t companion_verdict(int running_valid, const companion_version_t *running,
                                        const companion_version_t *pinned)
{
    if (!running_valid) return COMPANION_VERDICT_UNREADABLE;
    int c = companion_version_cmp(running, pinned);
    if (c == 0) return COMPANION_VERDICT_MATCH;
    return c < 0 ? COMPANION_VERDICT_UPDATE_AVAILABLE : COMPANION_VERDICT_NEWER_THAN_PINNED;
}

static inline const char *companion_verdict_name(uint8_t verdict)
{
    switch (verdict) {
    case COMPANION_VERDICT_MATCH:              return "match";
    case COMPANION_VERDICT_UPDATE_AVAILABLE:   return "update-available";
    case COMPANION_VERDICT_NEWER_THAN_PINNED:  return "newer-than-pinned";
    default:                                   return "unreadable";
    }
}

/* Whether ACTIVATE is sent for a slave running `running`: not when it is older than 2.6.0
 * (its END already switched image) nor when the version is unreadable (the oldest slaves are
 * the ones that answer no version request). */
static inline int companion_activate_needed(int running_valid, const companion_version_t *running)
{
    if (!running_valid) return 0;
    if (running->major != COMPANION_ACTIVATE_MIN_MAJOR)
        return running->major > COMPANION_ACTIVATE_MIN_MAJOR;
    return running->minor >= COMPANION_ACTIVATE_MIN_MINOR;
}
