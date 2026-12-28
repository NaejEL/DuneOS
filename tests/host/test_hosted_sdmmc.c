/*
 * The transport of the WiFi companion on DuneOS's own controller driver: hosted_sdmmc.c, sdio_card.c, the
 * link and the engine, the shipped files, against a simulated controller and a simulated companion.
 */
#include "sdmmc_sim_hal.h"
#include "c6_sdio_sim.h"
#include "board_config.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/sdio_card.h"
#include "hosted_link.h"
#include "net/hosted/hal_wifi_hosted.h"
#include "tassert.h"

static char     trace[256];
static unsigned wakes, frames;
static uint64_t up_at_ns;               /* the firmware runs this long after the reset pulse */
static uint32_t start_ms = 1200;
static uint8_t *rx = sim_ram + 65536, *tx = sim_ram + 131072;
static uint8_t  got[2048];
static size_t   got_n;

void klog_write(char l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
void hosted_wake(void) { wakes++; }

static void time_passes(uint64_t ns)
{
    for (uint64_t end = sim.ns + ns; sim.ns < end;) {
        uint64_t step = end - sim.ns < 1000000u ? end - sim.ns : 1000000u;
        sim.ns += step;
        if (io.starting && up_at_ns && sim.ns >= up_at_ns) { io.starting = false; io_power(); c6_reset(); }
        sim.irq_line[1] = c6.raised != 0 && !io.starting;
        if (sim_until_interrupt(0)) (void)hal_isr();
    }
}
uint32_t osal_uptime_ms(void) { return (uint32_t)(sim.ns / 1000000u); }
void osal_delay_ms(uint32_t ms) { time_passes(ms * 1000000ull); }

int duneos_hal_gpio_set_dir(int pin, duneos_gpio_dir_t d)
{
    CHECK_INT(pin, 54); CHECK_INT(d, DUNEOS_GPIO_DIR_OUTPUT);
    strcat(trace, "out ");
    return 0;
}
int duneos_hal_gpio_set_level(int pin, int v)
{
    CHECK_INT(pin, 54);
    CHECK(hal_open[1]);                        /* the lines are driven once the slot is open */
    strcat(trace, v ? "high " : "low ");
    if (!v) { io.starting = true; up_at_ns = start_ms ? sim.ns + start_ms * 1000000ull : 0; }
    return 0;
}

static const hosted_port_t *p = &hosted_port;

static int go(void)
{
    /* esp_hosted's order, the lines driven first. The direction of the reset line is asked for by the first
     * reset and by the first after one that failed: the driver reserves the pad once, and a failed reset may
     * mean the line was made an input since. */
    static bool ask = true;
    trace[0] = '\0';
    uint32_t t0 = osal_uptime_ms();
    int rc = p->reset(NULL);
    CHECK(osal_uptime_ms() - t0 <= HOSTED_RESET_MS + 30u);
    CHECK_STR(trace, ask ? "out high low high " : "high low high ");
    ask = rc != 0;
    return rc;
}

static void begin(void)
{
    hal_start();
    memset(&io, 0, sizeof io);
    memset(&c6.fault, 0, sizeof c6.fault);
    sim.card[1] = io_chip;
    io.starting = true;
    start_ms = 1200;
    wakes = frames = 0;
}

static void clean(void)
{
    CHECK_INT(sim.viol, 0);
    CHECK_INT(io.wrong, 0);
    CHECK_INT(hal_double_opens, 0);
    for (unsigned i = 0; i < 64; i++) if (!(DUNEOS_SDIO_COMMANDS >> i & 1u)) CHECK_INT(io.cmds[i], 0);
}

static void on_frame(void *ctx, const hosted_frame_t *f)
{
    (void)ctx;
    frames++;
    got_n = f->len;
    memcpy(got, f->data, f->len);
}
static void c6_got(const hosted_frame_t *f) { got_n = f->len; memcpy(got, f->data, f->len); }

static void test_start(void)
{
    begin();
    CHECK_INT(go(), 0);
    CHECK_INT(hx->khz[1], 40000);
    CHECK_INT(io.lines, 4);
    CHECK_INT(io.fn0[0x02], 2);
    CHECK_INT(io.fn0[0x04], 3);
    CHECK_INT(io.fn0[0x10] | io.fn0[0x11] << 8, 512);
    CHECK_INT(io.fn0[0x110] | io.fn0[0x111] << 8, 512);
    clean();

    begin();                                            /* late, hesitating, and with no high speed */
    start_ms = 1650;
    io.not_ready = 3;
    io.slow_function = 5;
    io.no_high_speed = true;
    CHECK_INT(go(), 0);
    CHECK_INT(hx->khz[1], 20000);
    clean();

    begin();                                            /* ready, never */
    io.not_ready = 1000000;
    CHECK_INT(go(), -ETIMEDOUT);
    begin();
    io.slow_function = 1000000;
    CHECK_INT(go(), -ETIMEDOUT);
    begin();                                            /* nobody */
    start_ms = 0;
    CHECK_INT(go(), -ENODEV);
    p->arm(NULL);
    time_passes(100000000);
    CHECK_INT(wakes, 0);
    start_ms = 1200;
    CHECK_INT(go(), 0);                                 /* and then somebody */
    clean();
}

static hosted_link_t link;

static void linked(void)
{
    begin();
    CHECK_INT(go(), 0);
    c6.on_frame = c6_got;
    hosted_link_begin(&link, &p->bus);
    link.rx_buffers = SIM_BUFFERS;
    CHECK_INT(hosted_link_tell(&link, HOSTED_TELL_OPEN), 0);
    CHECK(c6.open);
}

static void drain(void) { for (int i = 0; i < 20 && hosted_link_read(&link, rx, on_frame, NULL) > 0; i++) { } }

static void test_frames(void)
{
    linked();
    uint8_t data[1500];
    for (unsigned n = 1; n <= sizeof data; n += 41) {
        for (unsigned i = 0; i < n; i++) data[i] = (uint8_t)(i * 5 + n);
        got_n = 0;
        c6_send(HOSTED_IF_STA, 0, 0, data, n);
        drain();
        CHECK_INT(got_n, n);
        CHECK(memcmp(got, data, n) == 0);

        hosted_frame_t f = { .ifc = HOSTED_IF_STA, .len = (uint16_t)n };
        hosted_frame_head(tx, &f);
        memcpy(tx + HOSTED_HEAD, data, n);
        got_n = 0;
        CHECK_INT(hosted_link_write(&link, tx, HOSTED_HEAD + n), 0);
        CHECK_INT(got_n, n);
        CHECK(memcmp(got, data, n) == 0);
    }
    /* many at once: reads of 4 KB */
    frames = 0;
    hal_longest_us[1] = 0;
    for (unsigned i = 0; i < 30; i++) c6_send(HOSTED_IF_STA, 0, 0, data, 1000 + i);
    drain();
    CHECK_INT(frames, 30);
    CHECK(hal_longest_us[1] <= DUNEOS_SDMMC_CHIP_TURN_US);
    printf("companion: the longest turn %u us\n", (unsigned)hal_longest_us[1]);
    clean();
}

static void test_the_interrupt(void)
{
    linked();
    drain();
    time_passes(5000000);
    CHECK_INT(wakes, 0);                                /* not armed */
    c6_send(HOSTED_IF_STA, 0, 0, "ab", 2);
    p->arm(NULL);
    time_passes(1000000);
    CHECK_INT(wakes, 1);
    time_passes(50000000);
    CHECK_INT(wakes, 1);                                /* once per arm, the line still low */
    p->arm(NULL);
    CHECK_INT(wakes, 2);                                /* low already: at once */
    drain();
    time_passes(1000);                                  /* the line goes up */
    p->arm(NULL);
    time_passes(50000000);
    CHECK_INT(wakes, 2);
    c6_send(HOSTED_IF_STA, 0, 0, "cd", 2);
    time_passes(2000000);
    CHECK_INT(wakes, 3);
    p->arm(NULL);                                       /* armed, and reset: forgotten */
    unsigned w = wakes;
    CHECK_INT(go(), 0);
    c6_raise(C6_NEW_PACKET);
    time_passes(20000000);
    CHECK_INT(wakes, w);
    clean();
}

static void test_bad_transfers(void)
{
    linked();
    uint8_t v[20];
    sim.fault.data_crc_at = 1;
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), -EILSEQ);
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), 0);
    sim.fault.reply_crc = true;
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), -EILSEQ);
    io.refuse = true;
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), -EIO);
    sim.fault.stuck = true;
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), -ETIMEDOUT);
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), 0);
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 18), -EINVAL);

    /* a frame is lost with its transfer, and the next one is not */
    uint8_t data[900] = { 1, 2, 3 };
    c6_send(HOSTED_IF_STA, 0, 0, data, 900);
    sim.fault.data_crc_at = 2;
    drain();
    frames = 0;
    c6_send(HOSTED_IF_STA, 0, 0, data, 700);
    drain();
    CHECK_INT(frames, 1);
    CHECK_INT(got_n, 700);

    /* the memory card's slot has its own faults and clock */
    CHECK_INT(hx->khz[1], 40000);
    io.starting = true;                                 /* it dies */
    uint64_t t0 = sim.ns;
    CHECK_INT(p->bus.reg_read(NULL, 0x50, v, 20), -ENODEV);
    CHECK((sim.ns - t0) / 1000u < 1000u);
    clean();
}

int main(void)
{
    test_start();
    test_frames();
    test_the_interrupt();
    test_bad_transfers();
    return t_report("test_hosted_sdmmc");
}
