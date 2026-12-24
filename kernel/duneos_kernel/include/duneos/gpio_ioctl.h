#pragma once

/*
 * GPIO character device for /dev/gpiochipN: Linux's <linux/gpio.h> v2 uAPI
 * (ADR 019), uniform across the native GPIO and the I2C expanders. Numbers and
 * layouts are Linux's, checked against the kernel's values by test_gpio_v2_abi.
 *
 *   int chip = open("/dev/gpiochip0", O_RDWR);
 *   uint32_t off[2]   = { 21, 22 };
 *   uint64_t flags[2] = { GPIO_V2_LINE_FLAG_OUTPUT, GPIO_V2_LINE_FLAG_OUTPUT };
 *   int req = gpio_v2_request(chip, off, 2, flags, 0x1, "app");   // 21 high, 22 low
 *   gpio_v2_set(req, 0x2, 0x2);                                    // 22 high
 *   close(req);
 *
 * Named deviations from Linux:
 *  - the line-request fd is an fd of the one global fd table, not an anon_inode;
 *  - at most 16 lines per request and 8 live requests system-wide (Linux: 64);
 *  - no debounce, no open-drain/open-source, no EVENT_CLOCK_REALTIME/HTE, no
 *    lineinfo watch (those answer -ENOTSUP / -ENOTTY);
 *  - only the native chip delivers edge events; an expander answers -ENOTSUP;
 *  - event timestamps are duneos_hal_monotonic_us() * 1000 (CLOCK_MONOTONIC
 *    ns at microsecond precision), taken in the ISR; line_seqno equals seqno;
 *  - a request with neither INPUT nor OUTPUT leaves the line's direction as it is;
 *  - edge flags select the physical level change, whatever ACTIVE_LOW says;
 *  - the consumer label is not kept: GET_LINEINFO reports it empty;
 *  - closing a request releases the lines, it does not reset their direction.
 *    The kernel closes the line fds an app leaves open when the app ends;
 *  - GPIO_V2_LINE_GET_VALUES with mask 0 reads every line of the request (Linux:
 *    -EINVAL);
 *  - the same offset twice in one request is -EBUSY (Linux: -EINVAL);
 *  - edge events of all requests share one 256-entry ring, each request keeping
 *    at most 64 undelivered events (older ones stay, newer ones are dropped), so a
 *    request nobody reads cannot starve the others; event_buffer_size is ignored.
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

typedef uint64_t gpio_aligned_u64 __attribute__((aligned(8)));

/* asm-generic/ioctl.h, with a private prefix: <sys/ioctl.h> may define _IOWR. */
#define GPIO_IOC(dir, nr, size) \
    (((unsigned)(dir) << 30) | ((unsigned)(size) << 16) | (0xB4u << 8) | (unsigned)(nr))
#define GPIO_IOC_READ   2u
#define GPIO_IOC_RW     3u

#define GPIO_MAX_NAME_SIZE 32

struct gpiochip_info {
    char     name[GPIO_MAX_NAME_SIZE];
    char     label[GPIO_MAX_NAME_SIZE];
    uint32_t lines;
};

#define GPIO_V2_LINES_MAX          64
#define GPIO_V2_LINE_NUM_ATTRS_MAX 10

#define GPIO_V2_LINE_FLAG_USED                 (1ULL << 0)
#define GPIO_V2_LINE_FLAG_ACTIVE_LOW           (1ULL << 1)
#define GPIO_V2_LINE_FLAG_INPUT                (1ULL << 2)
#define GPIO_V2_LINE_FLAG_OUTPUT               (1ULL << 3)
#define GPIO_V2_LINE_FLAG_EDGE_RISING          (1ULL << 4)
#define GPIO_V2_LINE_FLAG_EDGE_FALLING         (1ULL << 5)
#define GPIO_V2_LINE_FLAG_OPEN_DRAIN           (1ULL << 6)
#define GPIO_V2_LINE_FLAG_OPEN_SOURCE          (1ULL << 7)
#define GPIO_V2_LINE_FLAG_BIAS_PULL_UP         (1ULL << 8)
#define GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN       (1ULL << 9)
#define GPIO_V2_LINE_FLAG_BIAS_DISABLED        (1ULL << 10)
#define GPIO_V2_LINE_FLAG_EVENT_CLOCK_REALTIME (1ULL << 11)
#define GPIO_V2_LINE_FLAG_EVENT_CLOCK_HTE      (1ULL << 12)

struct gpio_v2_line_values {
    gpio_aligned_u64 bits;
    gpio_aligned_u64 mask;
};

#define GPIO_V2_LINE_ATTR_ID_FLAGS         1
#define GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES 2
#define GPIO_V2_LINE_ATTR_ID_DEBOUNCE      3

struct gpio_v2_line_attribute {
    uint32_t id;
    uint32_t padding;
    union {
        gpio_aligned_u64 flags;
        gpio_aligned_u64 values;
        uint32_t         debounce_period_us;
    };
};

struct gpio_v2_line_config_attribute {
    struct gpio_v2_line_attribute attr;
    gpio_aligned_u64              mask;
};

struct gpio_v2_line_config {
    gpio_aligned_u64                     flags;
    uint32_t                             num_attrs;
    uint32_t                             padding[5];
    struct gpio_v2_line_config_attribute attrs[GPIO_V2_LINE_NUM_ATTRS_MAX];
};

struct gpio_v2_line_request {
    uint32_t                   offsets[GPIO_V2_LINES_MAX];
    char                       consumer[GPIO_MAX_NAME_SIZE];
    struct gpio_v2_line_config config;
    uint32_t                   num_lines;
    uint32_t                   event_buffer_size;
    uint32_t                   padding[5];
    int32_t                    fd;
};

struct gpio_v2_line_info {
    char                          name[GPIO_MAX_NAME_SIZE];
    char                          consumer[GPIO_MAX_NAME_SIZE];
    uint32_t                      offset;
    uint32_t                      num_attrs;
    gpio_aligned_u64              flags;
    struct gpio_v2_line_attribute attrs[GPIO_V2_LINE_NUM_ATTRS_MAX];
    uint32_t                      padding[4];
};

#define GPIO_V2_LINE_EVENT_RISING_EDGE  1
#define GPIO_V2_LINE_EVENT_FALLING_EDGE 2

struct gpio_v2_line_event {
    gpio_aligned_u64 timestamp_ns;
    uint32_t         id;
    uint32_t         offset;
    uint32_t         seqno;
    uint32_t         line_seqno;
    uint32_t         padding[6];
};

_Static_assert(sizeof(struct gpiochip_info) == 68, "gpiochip_info");
_Static_assert(sizeof(struct gpio_v2_line_values) == 16, "gpio_v2_line_values");
_Static_assert(sizeof(struct gpio_v2_line_attribute) == 16, "gpio_v2_line_attribute");
_Static_assert(sizeof(struct gpio_v2_line_config) == 272, "gpio_v2_line_config");
_Static_assert(sizeof(struct gpio_v2_line_request) == 592, "gpio_v2_line_request");
_Static_assert(sizeof(struct gpio_v2_line_info) == 256, "gpio_v2_line_info");
_Static_assert(sizeof(struct gpio_v2_line_event) == 48, "gpio_v2_line_event");

#define GPIO_GET_CHIPINFO_IOCTL         GPIO_IOC(GPIO_IOC_READ, 0x01, sizeof(struct gpiochip_info))
#define GPIO_V2_GET_LINEINFO_IOCTL      GPIO_IOC(GPIO_IOC_RW, 0x05, sizeof(struct gpio_v2_line_info))
#define GPIO_V2_GET_LINE_IOCTL          GPIO_IOC(GPIO_IOC_RW, 0x07, sizeof(struct gpio_v2_line_request))
#define GPIO_V2_LINE_SET_CONFIG_IOCTL   GPIO_IOC(GPIO_IOC_RW, 0x0D, sizeof(struct gpio_v2_line_config))
#define GPIO_V2_LINE_GET_VALUES_IOCTL   GPIO_IOC(GPIO_IOC_RW, 0x0E, sizeof(struct gpio_v2_line_values))
#define GPIO_V2_LINE_SET_VALUES_IOCTL   GPIO_IOC(GPIO_IOC_RW, 0x0F, sizeof(struct gpio_v2_line_values))

/*
 * Request `n` lines of a chip fd, each with its own flags (flags[i] for
 * offsets[i]); output lines start at bit i of `out_values`. Returns the line
 * fd, or -1 with errno. The request struct is 592 B, so it lives on the heap:
 * a captured run's stack is too small for it.
 */
static inline int gpio_v2_request(int chip_fd, const uint32_t *offsets, unsigned n,
                                  const uint64_t *flags, uint64_t out_values,
                                  const char *consumer)
{
    if (n == 0 || n > GPIO_V2_LINES_MAX) { errno = EINVAL; return -1; }
    struct gpio_v2_line_request *rq = calloc(1, sizeof(*rq));
    if (!rq) { errno = ENOMEM; return -1; }

    rq->num_lines = n;
    memcpy(rq->offsets, offsets, n * sizeof(uint32_t));
    if (consumer) strncpy(rq->consumer, consumer, GPIO_MAX_NAME_SIZE - 1);
    rq->config.flags = flags[0];

    /* Line bits are built by doubling, not shifting: a 64-bit shift links libgcc's helpers into
     * every app that requests a line, and RAM is the priority. */
    unsigned na = 0;
    uint64_t done = 0, all = 0, ibit = 1;
    for (unsigned i = 0; i < n; i++, ibit += ibit) {
        all |= ibit;
        if (done & ibit || flags[i] == flags[0]) continue;
        if (na == GPIO_V2_LINE_NUM_ATTRS_MAX) { free(rq); errno = E2BIG; return -1; }
        uint64_t mask = 0, jbit = ibit;
        for (unsigned j = i; j < n; j++, jbit += jbit)
            if (flags[j] == flags[i]) mask |= jbit;
        done |= mask;
        rq->config.attrs[na].attr.id    = GPIO_V2_LINE_ATTR_ID_FLAGS;
        rq->config.attrs[na].attr.flags = flags[i];
        rq->config.attrs[na].mask       = mask;
        na++;
    }
    if (out_values) {
        if (na == GPIO_V2_LINE_NUM_ATTRS_MAX) { free(rq); errno = E2BIG; return -1; }
        rq->config.attrs[na].attr.id     = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
        rq->config.attrs[na].attr.values = out_values;
        rq->config.attrs[na].mask        = all;
        na++;
    }
    rq->config.num_attrs = na;

    int rc = ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, rq);
    int fd = rc == 0 ? rq->fd : -1;
    free(rq);
    return fd;
}

/* gpio_v2_request() when every line shares `flags`: no per-flag attribute, so far less code in
 * the app that carries it. */
static inline int gpio_v2_request_same(int chip_fd, const uint32_t *offsets, unsigned n,
                                       uint64_t flags, uint64_t out_values, const char *consumer)
{
    if (n == 0 || n > GPIO_V2_LINES_MAX) { errno = EINVAL; return -1; }
    struct gpio_v2_line_request *rq = calloc(1, sizeof(*rq));
    if (!rq) { errno = ENOMEM; return -1; }

    rq->num_lines = n;
    memcpy(rq->offsets, offsets, n * sizeof(uint32_t));
    if (consumer) strncpy(rq->consumer, consumer, GPIO_MAX_NAME_SIZE - 1);
    rq->config.flags = flags;
    if (out_values) {
        uint64_t all = 0;
        for (unsigned i = 0; i < n; i++) all += all + 1;
        rq->config.num_attrs             = 1;
        rq->config.attrs[0].attr.id      = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
        rq->config.attrs[0].attr.values  = out_values;
        rq->config.attrs[0].mask         = all;
    }

    int rc = ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, rq);
    int fd = rc == 0 ? rq->fd : -1;
    free(rq);
    return fd;
}

static inline int gpio_v2_get(int line_fd, uint64_t mask, uint64_t *bits)
{
    struct gpio_v2_line_values lv = { .bits = 0, .mask = mask };
    int rc = ioctl(line_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &lv);
    if (rc == 0 && bits) *bits = lv.bits;
    return rc;
}

static inline int gpio_v2_set(int line_fd, uint64_t mask, uint64_t bits)
{
    struct gpio_v2_line_values lv = { .bits = bits, .mask = mask };
    return ioctl(line_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &lv);
}
