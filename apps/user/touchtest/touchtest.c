#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "duneos/gfx.h"
#include "duneos/gpio_ioctl.h"
#include "duneos/i2c_ioctl.h"

#define RED   GFX_RGB(220, 30, 30)
#define GREEN GFX_RGB(20, 200, 60)
#define GREY  GFX_RGB(60, 60, 60)

static int i2c_fd, gpio_fd;

static void nap_us(long us)
{
    struct timespec t = { us / 1000000, (us % 1000000) * 1000 };
    nanosleep(&t, NULL);
}

static uint32_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static void gpio_out(int pin, int v)
{
    gpio_req_t r = { .line = (uint8_t)pin, .dir = GPIO_DIR_OUTPUT };
    ioctl(gpio_fd, GPIOCHIP_SET_DIR, &r);
    r.val = (uint8_t)v;
    ioctl(gpio_fd, GPIOCHIP_SET_VALUE, &r);
}

static int rd16(uint8_t addr, uint8_t r0, uint8_t r1, uint8_t *buf, int n)
{
    uint8_t reg[2] = { r0, r1 };
    struct i2c_msg m[2] = {
        { .addr = addr, .flags = 0, .len = 2, .buf = reg },
        { .addr = addr, .flags = I2C_M_RD, .len = (uint16_t)n, .buf = buf },
    };
    struct i2c_rdwr_ioctl_data x = { .msgs = m, .nmsgs = 2 };
    return ioctl(i2c_fd, I2C_RDWR, &x);
}

static int probe(uint8_t addr)
{
    struct i2c_msg p = { .addr = addr, .flags = 0, .len = 0, .buf = NULL };
    struct i2c_rdwr_ioctl_data x = { .msgs = &p, .nmsgs = 1 };
    return ioctl(i2c_fd, I2C_RDWR, &x) == 0;
}

static void line(gfx_ctx_t *g, int y, const char *s, uint16_t fg, uint16_t bg, int sc)
{
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    gfx_rect(g, 0, y, w, 8 * sc + 8, bg);
    gfx_text_scaled(g, 16, y + 4, s, fg, bg, sc);
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) return;
    i2c_fd = open("/dev/i2c-0", O_RDWR);
    gpio_fd = open("/dev/gpiochip0", O_RDWR);
    gfx_fill(g, GFX_BLACK);
    line(g, 20, "TEST TACTILE", GFX_WHITE, GFX_BLACK, 4);
    line(g, 80, "Touche l'ecran", GFX_WHITE, GFX_BLACK, 3);
    line(g, 120, "partout, souvent", GFX_WHITE, GFX_BLACK, 3);
    if (i2c_fd < 0 || gpio_fd < 0) {
        line(g, 200, i2c_fd < 0 ? "ERREUR /dev/i2c-0" : "ERREUR gpiochip0", GFX_WHITE, RED, 3);
        gfx_flush(g);
        sleep(30);
        gfx_close(g);
        return;
    }
    gpio_out(22, 0);
    nap_us(20000);
    gpio_out(22, 1);
    nap_us(200000);

    uint32_t t0 = ms(), last_draw = 0, last_scan = 0, last_hit = 0;
    unsigned polls = 0, hits = 0;
    uint8_t b[8] = { 0 };
    char s[64], extra[64] = "aucune";
    uint32_t last_rst = ms();
    for (;;) {
        if (!hits && ms() - last_rst > 30000) {
            last_rst = ms();
            gpio_out(22, 0);
            nap_us(20000);
            gpio_out(22, 1);
            nap_us(200000);
        }
        polls++;
        int ok = rd16(0x5A, 0xd0, 0x00, b, 7) == 0;
        if (!ok && (probe(0x5D) || probe(0x14) || probe(0x5A))) ok = 1;
        if (ok) { hits++; last_hit = ms(); }
        if (ms() - last_scan > 2000) {
            last_scan = ms();
            int n = 0;
            extra[0] = 0;
            for (int a = 0x08; a <= 0x77; a++)
                if (a != 0x18 && probe((uint8_t)a) && n < 6)
                    n += snprintf(extra + strlen(extra), sizeof extra - strlen(extra), " %02X", a) > 0;
            if (!n) strcpy(extra, "aucune");
        }
        if (ms() - last_draw > 300) {
            last_draw = ms();
            int alive = hits && ms() - last_hit < 1500;
            line(g, 200, alive ? "PUCE: REPOND !" : (hits ? "PUCE: a repondu" : "PUCE: SILENCE"),
                 GFX_WHITE, alive ? GREEN : (hits ? GREY : RED), 4);
            snprintf(s, sizeof s, "reponses: %u / %u", hits, polls);
            line(g, 280, s, GFX_WHITE, GFX_BLACK, 3);
            snprintf(s, sizeof s, "octets: %02X %02X %02X %02X %02X", b[0], b[1], b[2], b[3], b[4]);
            line(g, 330, s, GFX_WHITE, GFX_BLACK, 3);
            snprintf(s, sizeof s, "autres adr:%s", extra);
            line(g, 380, s, GFX_WHITE, GFX_BLACK, 3);
            snprintf(s, sizeof s, "temps: %us", (unsigned)((ms() - t0) / 1000));
            line(g, 430, s, GFX_WHITE, GFX_BLACK, 3);
            gfx_flush(g);
        }
        nap_us(50000);
    }
    close(i2c_fd);
    close(gpio_fd);
    gfx_close(g);
}
