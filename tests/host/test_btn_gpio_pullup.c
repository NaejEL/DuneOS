/*
 * test_btn_gpio_pullup.c — which GPIOCHIP ioctls the btn_gpio daemon issues at
 * start-up, from the shipped apps/system/btn_gpio/btn_gpio.c against a fake
 * kernel. Built twice: with DUNEOS_BTN_GPIO_PULLUP { 0, 0, 0 } in the board
 * header (no pull-up request) and without it (one per button).
 */
#include "tassert.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>

#include "btn_gpio.c"

static jmp_buf s_out;
static int     s_set_dir, s_set_pull, s_get_value;
static int     s_pulled_lines[DUNEOS_BTN_GPIO_COUNT];

void duneos_exit(int code)
{
    (void)code;
    longjmp(s_out, 2);
}

int open(const char *path, int flags, ...)
{
    (void)flags;
    return path[1] == 'd' && path[5] == 'g' ? 3 : 4;
}

int close(int fd)
{
    (void)fd;
    return 0;
}

int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    gpio_req_t *r = va_arg(ap, gpio_req_t *);
    va_end(ap);
    if (fd != 3) return 0;
    switch (req) {
    case GPIOCHIP_SET_DIR:
        s_set_dir++;
        break;
    case GPIOCHIP_SET_PULL:
        if (s_set_pull < DUNEOS_BTN_GPIO_COUNT) s_pulled_lines[s_set_pull] = r->line;
        s_set_pull++;
        CHECK_INT(r->pull, GPIO_PULL_UP);
        break;
    case GPIOCHIP_GET_VALUE:
        s_get_value++;
        r->val = 1;
        break;
    default:
        break;
    }
    return 0;
}

int usleep(unsigned int us)
{
    (void)us;
    longjmp(s_out, 1);
}

static void test_startup_ioctls(void)
{
    if (setjmp(s_out) == 0) app_main();

    CHECK_INT(s_set_dir, DUNEOS_BTN_GPIO_COUNT);
    CHECK_INT(s_get_value, DUNEOS_BTN_GPIO_COUNT);
#ifdef DUNEOS_BTN_GPIO_PULLUP
    CHECK_INT(s_set_pull, 0);
#else
    CHECK_INT(s_set_pull, DUNEOS_BTN_GPIO_COUNT);
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) CHECK_INT(s_pulled_lines[i], s_pins[i]);
#endif
}

int main(void)
{
    test_startup_ioctls();
#ifdef DUNEOS_BTN_GPIO_PULLUP
    return t_report("test_btn_gpio_nopullup");
#else
    return t_report("test_btn_gpio_pullup");
#endif
}
