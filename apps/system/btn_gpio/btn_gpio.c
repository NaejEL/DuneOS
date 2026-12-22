/*
 * btn_gpio — userspace GPIO button scanner daemon.
 *
 * Replaces the in-kernel btn_gpio.c (24-debt #5). Polls a list of GPIOs
 * declared in board.yaml `buttons:` and injects INPUT_EV_KEY press/release
 * events into /dev/input/event0 via ioctl(INPUT_INJECT_EVENT).
 *
 * All buttons are active-LOW. The internal pull-up is enabled unless the board
 * declares `pull_up: false` for a button (an input-only pad with an external
 * pull-up). 10 ms poll period provides natural contact debounce.
 *
 * Board-agnostic: pin numbers come from <duneos/board.h>, emitted by
 * boardgen.py from the active board's YAML. Each button declares an `intent:`
 * there and boardgen derives the key code it injects, so the apps that read
 * raw codes keep seeing what they always saw while sdk/input translates the
 * same event into the intent.
 */

#include <duneos/board.h>

extern void duneos_exit(int code);

#ifndef DUNEOS_BTN_GPIO_COUNT
/* Board has no `buttons:` section — daemon is a no-op stub here. */
void app_main(void) { duneos_exit(0); }
#else

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include <duneos/gpio_ioctl.h>
#include <duneos/input_ioctl.h>

extern int usleep(unsigned int useconds);

#define SCAN_PERIOD_MS  10

static const int     s_pins[DUNEOS_BTN_GPIO_COUNT]  = DUNEOS_BTN_GPIO_PINS;
static const uint8_t s_codes[DUNEOS_BTN_GPIO_COUNT] = DUNEOS_BTN_GPIO_CODES;
#ifdef DUNEOS_BTN_GPIO_PULLUP
static const uint8_t s_pullup[DUNEOS_BTN_GPIO_COUNT] = DUNEOS_BTN_GPIO_PULLUP;
#endif
static bool          s_prev[DUNEOS_BTN_GPIO_COUNT];

void app_main(void)
{
    int gpio_fd  = open("/dev/gpiochip0", O_RDWR);
    if (gpio_fd  < 0) duneos_exit(2);
    int input_fd = open(DUNEOS_INPUT_DEV, O_RDWR);
    if (input_fd < 0) { close(gpio_fd); duneos_exit(3); }

    uint32_t offsets[DUNEOS_BTN_GPIO_COUNT];
    uint64_t flags[DUNEOS_BTN_GPIO_COUNT];
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
        offsets[i] = (uint32_t)s_pins[i];
        flags[i]   = GPIO_V2_LINE_FLAG_INPUT;
#ifdef DUNEOS_BTN_GPIO_PULLUP
        if (!s_pullup[i]) continue;
#endif
        flags[i] |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
    }
    int line_fd = gpio_v2_request(gpio_fd, offsets, DUNEOS_BTN_GPIO_COUNT, flags, 0, "btn_gpio");
    if (line_fd < 0) { close(input_fd); close(gpio_fd); duneos_exit(4); }
    memset(s_prev, 0, sizeof(s_prev));

    for (;;) {
        uint64_t levels = ~0ULL;
        if (gpio_v2_get(line_fd, 0, &levels) < 0) {
            usleep(SCAN_PERIOD_MS * 1000);
            continue;
        }
        for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
            bool pressed = !((levels >> i) & 1u);
            if (pressed == s_prev[i]) continue;
            s_prev[i] = pressed;
            input_event_t ev = {
                .time_ms = 0,
                .type    = INPUT_EV_KEY,
                .code    = s_codes[i],
                .value   = pressed ? INPUT_VAL_PRESS : INPUT_VAL_RELEASE,
            };
            ioctl(input_fd, INPUT_INJECT_EVENT, &ev);
        }
        usleep(SCAN_PERIOD_MS * 1000);
    }
}
#endif  /* DUNEOS_BTN_GPIO_COUNT */
