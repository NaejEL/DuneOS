/*
 * test_disp — a panel driven from the app (libdisp). It leaves on the screen, to be judged by a person: three bars,
 * red, green and blue from left to right; a white square in the top left corner; a white line one pixel wide on
 * the four edges. The picture is upright when the square is at the top left. Then the time of a full frame, and what
 * the calls that make it cost by themselves.
 */
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "duneos/board.h"
#include "duneos/disp.h"
#include "duneos/spidev.h"

extern void duneos_exit(int code);
extern int  dprintf(int fd, const char *fmt, ...);

#define RUNS      20
#define SQUARE_PX 30
#define ROWS_PX   960     /* whole rows of one push */

#define RED   0xF800u
#define GREEN 0x07E0u
#define BLUE  0x001Fu
#define WHITE 0xFFFFu

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000u);
}

/* The panel is given bytes it does not wait for: they land after the last pixel and are drawn over. */
static void calls(void)
{
#ifdef DUNEOS_DISPLAY_SPI_DEV
    static uint8_t bytes[640];
    static const uint16_t k_len[] = { 1, 40, 344, 640 };
    int fd = open(DUNEOS_DISPLAY_SPI_DEV, O_RDWR);
    if (fd < 0) return;
    uint32_t hz = DUNEOS_DISPLAY_FREQ_HZ;
    ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &hz);
    uint32_t t0 = now_us();
    for (int i = 0; i < 1000; i++) ioctl(fd, SPI_IOC_RD_MAX_SPEED_HZ, &hz);
    dprintf(STDOUT_FILENO, "test_disp: an ioctl %u ns", (unsigned)(now_us() - t0));
    for (unsigned k = 0; k < sizeof(k_len) / sizeof(k_len[0]); k++) {
        t0 = now_us();
        for (int i = 0; i < 100; i++) write(fd, bytes, k_len[k]);
        dprintf(STDOUT_FILENO, ", a write of %u B %u us", (unsigned)k_len[k], (unsigned)((now_us() - t0) / 100));
    }
    dprintf(STDOUT_FILENO, "\n");
    close(fd);
#endif
}

static uint16_t pixel(int x, int y, int w, int h)
{
    if (x == 0 || y == 0 || x == w - 1 || y == h - 1 || (x < SQUARE_PX && y < SQUARE_PX)) return WHITE;
    int bar = x * 3 / w;
    return bar == 0 ? RED : bar == 1 ? GREEN : BLUE;
}

static void frame(disp_ctx_t *d, int w, int h)
{
    static uint16_t rows[ROWS_PX];
    int per = ROWS_PX / w;
    for (int y = 0; y < h; y += per) {
        int n = h - y < per ? h - y : per;
        for (int i = 0; i < n * w; i++) rows[i] = pixel(i % w, y + i / w, w, h);
        disp_write_area(d, 0, (uint16_t)y, (uint16_t)w, (uint16_t)n, rows);
    }
}

void app_main(void)
{
    disp_ctx_t *d = disp_open();
    if (!d) {
        dprintf(STDOUT_FILENO, "test_disp: the display did not open: %s%s\n", strerror(errno),
                errno == EBUSY ? " (another app holds it: stop launcher)" : "");
        duneos_exit(1);
    }
    int w = disp_width(d), h = disp_height(d);

    calls();
    uint32_t t0 = now_us();
    for (int i = 0; i < RUNS; i++) (void)disp_fill_area(d, 0, 0, (uint16_t)w, (uint16_t)h, i & 1 ? 0u : WHITE);
    uint32_t fill = (now_us() - t0) / RUNS;

    t0 = now_us();
    for (int i = 0; i < RUNS; i++) frame(d, w, h);
    uint32_t drawn = (now_us() - t0) / RUNS;

    dprintf(STDOUT_FILENO, "test_disp: %dx%d, one colour %u us, the pattern %u us per frame\n", w, h, (unsigned)fill,
            (unsigned)drawn);
    disp_close(d);
    duneos_exit(0);
}
