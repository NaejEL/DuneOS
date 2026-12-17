/*
 * uart_echo — echoes /dev/uart0, and where a board has none, checks /dev/uart1
 * against itself.
 *
 * The self-check is the termios acceptance test: it sets 9600, 115200 and
 * 256000 baud 8N1 through tcsetattr, and at each rate writes a pattern and
 * expects the same bytes back. It needs a jumper wire between the TX and RX
 * pins of the port (the CardPuter's Grove G1 and G2) and nothing else on the
 * port: the LD2450 radar must be unplugged.
 */

#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

extern void duneos_exit(int code);
extern int dprintf(int fd, const char *fmt, ...);

#define LOOP_DEV       "/dev/uart1"
#define PATTERN_BYTES  16
#define READ_ATTEMPTS  20

typedef struct {
    speed_t  code;
    uint32_t rate;
} loop_rate_t;

static const loop_rate_t k_rates[] = {
    { B9600,   9600 },
    { B115200, 115200 },
    { BOTHER,  256000 },
};

static int set_rate(int fd, const loop_rate_t *r)
{
    struct termios t;
    if (tcgetattr(fd, &t) != 0) return -1;
    cfmakeraw(&t);
    t.c_cflag |= CREAD | CLOCAL;
    if (cfsetospeed(&t, r->code) != 0) return -1;
    t.c_ospeed = r->rate;
    t.c_ispeed = r->rate;
    return tcsetattr(fd, TCSAFLUSH, &t);
}

static int loop_at(int fd, const loop_rate_t *r)
{
    uint8_t tx[PATTERN_BYTES], rx[PATTERN_BYTES];
    for (int i = 0; i < PATTERN_BYTES; i++) tx[i] = (uint8_t)(0xA5 ^ (i * 17));

    if (set_rate(fd, r) != 0) return -1;
    if (write(fd, tx, sizeof(tx)) != (ssize_t)sizeof(tx)) return -2;
    if (tcdrain(fd) != 0) return -3;

    size_t got = 0;
    for (int a = 0; a < READ_ATTEMPTS && got < sizeof(rx); a++) {
        ssize_t n = read(fd, rx + got, sizeof(rx) - got);
        if (n < 0) return -4;
        got += (size_t)n;
    }
    return (got == sizeof(rx) && memcmp(tx, rx, sizeof(tx)) == 0) ? 0 : -5;
}

static int loopback_check(void)
{
    int fd = open(LOOP_DEV, O_RDWR);
    if (fd < 0) return -1;

    int failed = 0;
    for (unsigned i = 0; i < sizeof(k_rates) / sizeof(k_rates[0]); i++) {
        int rc = loop_at(fd, &k_rates[i]);
        dprintf(STDOUT_FILENO, "%s %u baud: %s (%d)\n", LOOP_DEV, (unsigned)k_rates[i].rate,
               rc == 0 ? "ok" : "FAIL", rc);
        if (rc != 0) failed = 1;
    }
    close(fd);
    return failed;
}

void app_main(void)
{
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) {
        int rc = loopback_check();
        if (rc >= 0) duneos_exit(rc);
        fd = STDIN_FILENO;
    }

    const char banner[] = "uart_echo — press Ctrl-C to exit\r\n";
    write(fd > 1 ? fd : STDOUT_FILENO, banner, strlen(banner));

    char buf[64];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        /* Ctrl-C = 0x03 */
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\x03') {
                if (fd > 1) close(fd);
                duneos_exit(0);
            }
        }
        write(fd > 1 ? fd : STDOUT_FILENO, buf, n);
    }

    if (fd > 1) close(fd);
    duneos_exit(0);
}
