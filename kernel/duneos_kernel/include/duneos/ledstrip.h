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

#define LEDSTRIP_TRIG_NONE    0   /* the kernel draws nothing on its own */
#define LEDSTRIP_TRIG_COMET   1   /* the head follows the knob, a palette tail behind it */
#define LEDSTRIP_TRIG_WHEEL   2   /* the palette is laid around the ring and turns with the knob */
#define LEDSTRIP_TRIG_GAUGE   3   /* an arc grows and shrinks with the turns */
#define LEDSTRIP_TRIG_RAINBOW 4   /* the rainbow's phase follows the knob */
#define LEDSTRIP_TRIG_AMBIENT 5   /* a led_fx effect runs while the screen is on */

/*
 * SET_TRIGGER: a mode above LEDSTRIP_TRIG_AMBIENT, or an ambient `fx` that is not a
 * led_fx_id_t the ring can run, is EINVAL; any mode but NONE on a strip with no ring
 * is ENOTSUP. `pal_src` says where the palette comes from: LEDSTRIP_PAL_RAW, `pal` itself,
 * 16 entries of R,G,B in linear light, 16-bit (the layout of led_palette16_t);
 * LEDSTRIP_PAL_STOPS, the kernel builds it from the `pal_arg` (2..LEDSTRIP_STOPS_MAX) sRGB
 * colours of `stops` through the OKLab gradient of lib/ledfx; LEDSTRIP_PAL_BUILTIN, the FastLED
 * palette `pal_arg` (led_palette_id_t); LEDSTRIP_PAL_THEME, row `pal_arg` of the table of system
 * theme palettes dbt builds into the kernel (a theme's index in /share/themes.bin). The last
 * three keep the colour engine out of every app that sets the ring; EINVAL for a count, an id or
 * a theme out of range. With no SET_TRIGGER yet the ring runs the default theme's palette.
 * GET_TRIGGER always answers RAW with the palette in use. level (0..255) scales it; speed and intensity are
 * led_fx_params_t's. A press ripples in every mode but NONE. `frames` is read-only: the frames
 * the trigger has sent since boot, `claimed` whether it holds the RMT channel. Works on either
 * kind of descriptor.
 */
#define LEDSTRIP_PAL_RAW     0
#define LEDSTRIP_PAL_STOPS   1
#define LEDSTRIP_PAL_BUILTIN 2
#define LEDSTRIP_PAL_THEME   3
#define LEDSTRIP_STOPS_MAX   12

typedef struct {
    uint8_t  mode;
    uint8_t  fx;
    uint8_t  speed;
    uint8_t  intensity;
    uint8_t  level;
    uint8_t  claimed;          /* read-only: the ring holds its RMT channel (an effect runs or lingers) */
    uint8_t  pal_src;
    uint8_t  pal_arg;
    uint16_t pal[16][3];
    uint32_t frames;
    uint32_t stops[LEDSTRIP_STOPS_MAX];   /* 0xRRGGBB, PAL_STOPS only */
} duneos_ledstrip_trigger_t;

_Static_assert(sizeof(duneos_ledstrip_trigger_t) == 156, "duneos_ledstrip_trigger_t is ABI");

#define LEDSTRIP_FRAME_MAX 16

/* The last frame sent by anyone, R,G,B per pixel after both limits; n pixels are
 * returned, the first LEDSTRIP_FRAME_MAX of a longer strip. The three times say where that
 * frame's time went, in microseconds (saturating at 65535): `emit_us` the limits and the wire
 * reorder, `queue_us` handing the symbols to the transmitter, `wait_us` until the last pulse
 * and the latch were out (the wire time plus whatever delayed the task's wake-up). `render_us` is
 * what the ring trigger took to draw the frame (0 for a frame an app wrote) and `at_ms` the
 * monotonic clock, in milliseconds, when the frame was built. */
typedef struct {
    uint16_t count;
    uint16_t n;
    uint8_t  rgb[3 * LEDSTRIP_FRAME_MAX];
    uint16_t emit_us;
    uint16_t queue_us;
    uint16_t wait_us;
    uint16_t render_us;
    uint32_t at_ms;
} duneos_ledstrip_frame_t;

_Static_assert(sizeof(duneos_ledstrip_frame_t) == 64, "duneos_ledstrip_frame_t is ABI");
