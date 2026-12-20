#pragma once

/*
 * /dev/ledstrip<N> — one addressable RGB strip (WS2812, SK6812), N in the order
 * board.yaml declares its `leds:` entries of those types.
 *
 * write() takes packed R,G,B triplets in linear-light PWM units (0 = off, 255 =
 * full duty), always in R,G,B order: the kernel reorders them to the strip's wire
 * order. One write is one frame and returns once the frame and the latch are on
 * the wire. A write of fewer pixels than the strip has updates only the first
 * ones; a longer one is cut to the strip. A length that is zero or not a
 * multiple of 3 is EINVAL.
 *
 * The kernel enforces the board's limits on every frame: board.yaml's
 * max_brightness first, then the current budget max_ma (FastLED's model: 16, 11
 * and 15 mA per full R, G, B channel, 1 mA per LED idle). A frame over budget is
 * scaled down, never refused; LEDSTRIP_GET_INFO reports the scale applied to
 * the last frame.
 *
 * One writer at a time: a second open for writing (O_WRONLY, O_RDWR) is EBUSY.
 * A writer's open() claims an RMT transmit channel and close() sends one black
 * frame, then releases it. If the board runs out of RMT blocks (the IR and
 * sub-GHz emitters hold the others) open() fails with EBUSY or ENOMEM.
 *
 * An open for reading only (O_RDONLY) is an observer: it claims nothing, any
 * number coexist with each other and with the writer, write() on it is EBADF,
 * and it carries the ioctls below. On a board whose strip is a ring around the
 * encoder (board.yaml `ring:`), the kernel lights it for the knob while no
 * writer holds the strip; a writer's open() hands the strip to the app and its
 * close() hands it back (ADR 081).
 *
 *   int fd = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY);
 *   duneos_ledstrip_info_t info;
 *   ioctl(fd, LEDSTRIP_GET_INFO, &info);
 *   uint8_t px[3 * 8] = { 255, 0, 0, ... };       // red first
 *   write(fd, px, 3 * info.count);
 *
 * Linux has no userspace character device for addressable strips: this node is
 * a named DuneOS invention (ADR 019 rollout).
 */

#include <stdint.h>

extern int ioctl(int fd, unsigned long request, ...);

#define LEDSTRIP_GET_INFO    0x01   /* → duneos_ledstrip_info_t */
#define LEDSTRIP_SET_TRIGGER 0x02   /* ← duneos_ledstrip_trigger_t: the ring's policy */
#define LEDSTRIP_GET_TRIGGER 0x03   /* → duneos_ledstrip_trigger_t */
#define LEDSTRIP_GET_FRAME   0x04   /* → duneos_ledstrip_frame_t: the last frame sent */

#define LEDSTRIP_CHIP_WS2812_ID 0
#define LEDSTRIP_CHIP_SK6812_ID 1

typedef struct {
    uint16_t count;           /* pixels */
    uint8_t  chip;            /* 0 WS2812, 1 SK6812 */
    uint8_t  order;           /* wire order: 0 GRB, 1 RGB, 2 BRG, 3 RBG, 4 GBR, 5 BGR */
    uint8_t  max_brightness;  /* board limit applied to every frame, 1..255 */
    uint8_t  cap_scale;       /* factor the current budget applied to the last frame, 255 = none */
    uint16_t max_ma;          /* board current budget */
    uint16_t est_ma;          /* estimate of the last frame, after both limits */
} duneos_ledstrip_info_t;

#define LEDSTRIP_TRIG_NONE  0   /* the kernel draws nothing on its own */
#define LEDSTRIP_TRIG_INPUT 1   /* the knob lights the ring (needs board.yaml `ring:`) */

/*
 * SET_TRIGGER: a mode other than the two above is EINVAL; LEDSTRIP_TRIG_INPUT on
 * a strip with no ring is ENOTSUP. colour is linear-light PWM like write(); level
 * (0..255) scales it. `frames` is read-only: the frames the trigger has sent
 * since boot. Works on either kind of descriptor.
 */
typedef struct {
    uint8_t  mode;
    uint8_t  level;
    uint8_t  r, g, b;
    uint8_t  reserved[3];
    uint32_t frames;
} duneos_ledstrip_trigger_t;

_Static_assert(sizeof(duneos_ledstrip_trigger_t) == 12, "duneos_ledstrip_trigger_t is ABI");

#define LEDSTRIP_FRAME_MAX 16

/* The last frame sent by anyone, R,G,B per pixel after both limits; n pixels are
 * returned, the first LEDSTRIP_FRAME_MAX of a longer strip. */
typedef struct {
    uint16_t count;
    uint16_t n;
    uint8_t  rgb[3 * LEDSTRIP_FRAME_MAX];
} duneos_ledstrip_frame_t;

_Static_assert(sizeof(duneos_ledstrip_frame_t) == 52, "duneos_ledstrip_frame_t is ABI");
