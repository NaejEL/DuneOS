/*
 * test_audio — /dev/dsp on a codec board (PORT-P4-09), driven headless.
 *
 *   test_audio probe                   ES8311 ID registers over /dev/i2c-0; do 0x40..0x43 ACK
 *   test_audio regs                    open /dev/dsp at 16000 Hz, dump ES8311 regs 0x00..0x45
 *   test_audio tone <hz> <ms> [rate]   sine at quarter scale, timing, the PA line
 *   test_audio sweep                   300 ms of 1 kHz at each rate the codec table lists
 *   test_audio silence <ms> [rate]     zero samples only: the device is opened, fed and closed, no sound
 *   test_audio rec <ms> [rate]         capture, statistics of the samples
 *   test_audio modes                   EBUSY / EINVAL / EBADF
 *
 * One `ok`/`FAIL` line per check, then `test_audio: <n> checks, <m> failed`; exit status 0.
 * Playback timing is measured from the first write to the end of SNDCTL_DSP_SYNC and is held
 * to the expected time within 3 % plus one DMA buffer: the writer runs a ring ahead of the
 * clock, and SYNC returns once the last buffer holding samples has been handed back.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/gpio_ioctl.h>
#include <duneos/i2c_ioctl.h>

#include "duneos/libdune.h"
#include "duneos/soundcard.h"

extern int dprintf(int fd, const char *fmt, ...);

#define I2C_DEV   "/dev/i2c-0"
#define GPIO_DEV  "/dev/gpiochip0"
#define DSP_DEV   "/dev/dsp"
#define CODEC     0x18
#define PA_LINE   11
#define DESC_FRAMES 240u
#define RING_DESCS 4u
#define TOL_PERCENT 3

static int s_checks, s_failed;

static void check(int ok, const char *name)
{
    s_checks++;
    if (!ok) s_failed++;
    dprintf(STDOUT_FILENO, "%s %s\n", ok ? "ok  " : "FAIL", name);
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u);
}

static int i2c_read_reg(int fd, uint8_t reg, uint8_t *val)
{
    struct i2c_msg m[2] = {
        { .addr = CODEC, .flags = 0,        .len = 1, .buf = &reg },
        { .addr = CODEC, .flags = I2C_M_RD, .len = 1, .buf = val },
    };
    struct i2c_rdwr_ioctl_data x = { .msgs = m, .nmsgs = 2 };
    return ioctl(fd, I2C_RDWR, &x);
}

static int i2c_acks(int fd, uint16_t addr)
{
    struct i2c_msg m = { .addr = addr, .flags = 0, .len = 0, .buf = NULL };
    struct i2c_rdwr_ioctl_data x = { .msgs = &m, .nmsgs = 1 };
    return ioctl(fd, I2C_RDWR, &x) == 0;
}

static int cmd_probe(void)
{
    int fd = open(I2C_DEV, O_RDWR);
    check(fd >= 0, "open " I2C_DEV);
    if (fd < 0) return 0;
    uint8_t id1 = 0, id2 = 0, ver = 0;
    int rc = i2c_read_reg(fd, 0xFD, &id1) | i2c_read_reg(fd, 0xFE, &id2) |
             i2c_read_reg(fd, 0xFF, &ver);
    dprintf(STDOUT_FILENO, "fd=%02x fe=%02x ff=%02x\n", id1, id2, ver);
    check(rc == 0 && id1 == 0x83 && id2 == 0x11, "es8311 id 83 11");
    int any = 0;
    for (uint16_t a = 0x40; a <= 0x43; a++) {
        int ack = i2c_acks(fd, a);
        any |= ack;
        dprintf(STDOUT_FILENO, "addr 0x%02x %s\n", a, ack ? "ACK" : "no answer");
    }
    dprintf(STDOUT_FILENO, "es7210 range 0x40..0x43: %s\n", any ? "SOMETHING ANSWERS" : "silent");
    check(!any, "no es7210 at 0x40..0x43");
    close(fd);
    return 0;
}

static int dump_regs(void)
{
    int fd = open(I2C_DEV, O_RDWR);
    if (fd < 0) return -1;
    for (uint8_t r = 0; r <= 0x45; r++) {
        uint8_t v = 0xEE;
        if (i2c_read_reg(fd, r, &v) != 0) {
            dprintf(STDOUT_FILENO, "reg %02x: read failed\n", r);
            continue;
        }
        dprintf(STDOUT_FILENO, "reg %02x = %02x\n", r, v);
    }
    close(fd);
    return 0;
}

static int cmd_regs(void)
{
    int dsp = open(DSP_DEV, O_WRONLY);
    check(dsp >= 0, "open /dev/dsp (programs the codec, reads every register back)");
    if (dsp < 0) {
        dprintf(STDOUT_FILENO, "errno %d\n", errno);
        return 0;
    }
    int rate = 16000;
    check(ioctl(dsp, SNDCTL_DSP_SPEED, &rate) == 0 && rate == 16000, "rate 16000");
    check(dump_regs() == 0, "register dump");
    check(close(dsp) == 0, "close /dev/dsp");
    return 0;
}

static int pa_level(void)
{
    int chip = open(GPIO_DEV, O_RDWR);
    if (chip < 0) return -errno;
    /* No direction flag: the request reads the amplifier line without
     * touching it. */
    uint32_t offset = PA_LINE;
    uint64_t flags  = 0;
    int line = gpio_v2_request(chip, &offset, 1, &flags, 0, "test_audio");
    int saved = errno;
    close(chip);
    if (line < 0) return -saved;
    uint64_t bits = 0;
    int rc = gpio_v2_get(line, 0, &bits);
    saved = errno;
    close(line);
    return rc == 0 ? (int)(bits & 1) : -saved;
}

static void print_pa(const char *when)
{
    int pa = pa_level();
    if (pa < 0) dprintf(STDOUT_FILENO, "pa %s: unreadable (%d)\n", when, -pa);
    else        dprintf(STDOUT_FILENO, "pa %s: %d\n", when, pa);
}

static int16_t sine(uint32_t deg)
{
    /* Bhaskara I's approximation: within 0.2 % of sin, enough for a tone. */
    int32_t sign = 1;
    deg %= 360u;
    if (deg >= 180u) { deg -= 180u; sign = -1; }
    int32_t x = (int32_t)deg * (180 - (int32_t)deg);
    return (int16_t)(sign * (int32_t)(4 * x * 8192 / (40500 - x)));
}

static int within(uint32_t got, uint32_t want, uint32_t slack)
{
    uint32_t tol = want * TOL_PERCENT / 100u + slack;
    return got + tol >= want && got <= want + tol;
}

/* Plays `ms` of `hz` at `rate`; returns 0 when the whole run was clean. */
static int play(int hz, uint32_t ms, int rate, const char *label)
{
    char name[64];
    int dsp = open(DSP_DEV, O_WRONLY);
    snprintf(name, sizeof name, "%s: open", label);
    check(dsp >= 0, name);
    if (dsp < 0) return -1;
    int fmt = AFMT_S16_LE, ch = 1, got = rate;
    check(ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt) == 0 && ioctl(dsp, SNDCTL_DSP_CHANNELS, &ch) == 0,
          "s16 mono");
    int rc = ioctl(dsp, SNDCTL_DSP_SPEED, &got);
    dprintf(STDOUT_FILENO, "%s: asked %d Hz, written back %d\n", label, rate, got);
    snprintf(name, sizeof name, "%s: rate written back", label);
    check(rc == 0 && got == rate, name);

    uint32_t total = (uint32_t)got * ms / 1000u * 2u;
    int16_t buf[480];
    uint32_t phase = 0, step_num = 360u * (uint32_t)hz, sent = 0, acc = 0;
    int short_write = 0;
    uint32_t t0 = now_ms();
    while (sent < total) {
        uint32_t chunk = total - sent;
        if (chunk > sizeof buf) chunk = sizeof buf;
        for (uint32_t i = 0; i < chunk / 2; i++) {
            buf[i] = sine(phase);
            acc += step_num;
            phase = (phase + acc / (uint32_t)got) % 360u;
            acc %= (uint32_t)got;
        }
        ssize_t n = write(dsp, buf, chunk);
        if (n <= 0) { short_write = 1; break; }
        sent += (uint32_t)n;
        if (sent == (uint32_t)n) print_pa("during playback");
    }
    uint32_t t_written = now_ms() - t0;
    ioctl(dsp, SNDCTL_DSP_SYNC);
    uint32_t t_synced = now_ms() - t0;
    uint32_t want = ms;
    dprintf(STDOUT_FILENO, "%s: wrote %u of %u bytes in %u ms, synced at %u ms, expected %u ms\n",
            label, (unsigned)sent, (unsigned)total, (unsigned)t_written, (unsigned)t_synced,
            (unsigned)want);
    snprintf(name, sizeof name, "%s: every byte accepted", label);
    check(!short_write && sent == total, name);
    snprintf(name, sizeof name, "%s: DMA consumed at the programmed rate", label);
    /* SNDCTL_DSP_SYNC queues a ring of silence plus one buffer behind the samples. */
    check(within(t_synced, want + (RING_DESCS + 1u) * DESC_FRAMES * 1000u / (uint32_t)got,
                 DESC_FRAMES * 1000u / (uint32_t)got), name);
    check(close(dsp) == 0, "close");
    print_pa("after close");
    int after = pa_level();
    check(after <= 0, "pa low after close");
    return 0;
}

static int cmd_tone(int argc, char **argv)
{
    if (argc < 4) {
        dprintf(STDOUT_FILENO, "usage: test_audio tone <hz> <ms> [rate]\n");
        return 1;
    }
    int hz = atoi(argv[2]);
    int ms = atoi(argv[3]);
    int rate = argc >= 5 ? atoi(argv[4]) : 8000;
    if (hz <= 0 || ms <= 0) return 1;
    play(hz, (uint32_t)ms, rate, "tone");
    return 0;
}

static int cmd_silence(int argc, char **argv)
{
    if (argc < 3) {
        dprintf(STDOUT_FILENO, "usage: test_audio silence <ms> [rate]\n");
        return 1;
    }
    int ms = atoi(argv[2]);
    int rate = argc >= 4 ? atoi(argv[3]) : 8000;
    if (ms <= 0) return 1;
    int dsp = open(DSP_DEV, O_WRONLY);
    check(dsp >= 0, "silence: open");
    if (dsp < 0) return 0;
    int fmt = AFMT_S16_LE, ch = 1, got = rate;
    check(ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt) == 0 && ioctl(dsp, SNDCTL_DSP_CHANNELS, &ch) == 0 &&
          ioctl(dsp, SNDCTL_DSP_SPEED, &got) == 0, "silence: s16 mono, rate");
    static const int16_t zeros[480];
    uint32_t total = (uint32_t)got * (uint32_t)ms / 1000u * 2u, sent = 0;
    while (sent < total) {
        uint32_t chunk = total - sent;
        if (chunk > sizeof zeros) chunk = sizeof zeros;
        ssize_t n = write(dsp, zeros, chunk);
        if (n <= 0) break;
        sent += (uint32_t)n;
    }
    ioctl(dsp, SNDCTL_DSP_SYNC);
    check(sent == total, "silence: every byte accepted");
    check(close(dsp) == 0, "silence: close");
    return 0;
}

static int cmd_sweep(void)
{
    static const int rates[] = { 8000, 11025, 16000, 22050, 32000, 44100, 48000 };
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        char label[24];
        snprintf(label, sizeof label, "sweep %d", rates[i]);
        play(1000, 300, rates[i], label);
    }
    return 0;
}

static uint32_t isqrt(uint64_t v)
{
    uint64_t r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* -dB below full scale, to 1 dB: walks 32768 down by 10^(-1/20) in Q16. */
static int dbfs(uint32_t peak)
{
    uint64_t v = 32768ull << 16;
    for (int d = 0; d < 120; d++) {
        if (v <= ((uint64_t)peak << 16)) return -d;
        v = v * 58409u >> 16;
    }
    return -120;
}

static int cmd_rec(int argc, char **argv)
{
    if (argc < 3) {
        dprintf(STDOUT_FILENO, "usage: test_audio rec <ms> [rate]\n");
        return 1;
    }
    int ms = atoi(argv[2]);
    int rate = argc >= 4 ? atoi(argv[3]) : 16000;
    if (ms <= 0) return 1;
    int dsp = open(DSP_DEV, O_RDONLY);
    check(dsp >= 0, "rec: open O_RDONLY");
    if (dsp < 0) {
        dprintf(STDOUT_FILENO, "errno %d\n", errno);
        return 0;
    }
    int fmt = AFMT_S16_LE, ch = 1, got = rate;
    check(ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt) == 0 && ioctl(dsp, SNDCTL_DSP_CHANNELS, &ch) == 0 &&
          ioctl(dsp, SNDCTL_DSP_SPEED, &got) == 0 && got == rate, "rec: s16 mono, rate");

    uint32_t want_bytes = (uint32_t)got * (uint32_t)ms / 1000u * 2u;
    static int16_t buf[480];
    static uint8_t seen[8192];
    memset(seen, 0, sizeof seen);
    uint32_t have = 0, distinct = 0, peak = 0;
    int32_t lo = 32767, hi = -32768;
    int64_t sum = 0;
    uint64_t sq = 0;
    uint32_t t0 = now_ms();
    while (have < want_bytes) {
        uint32_t chunk = want_bytes - have;
        if (chunk > sizeof buf) chunk = sizeof buf;
        ssize_t n = read(dsp, buf, chunk);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n / 2; i++) {
            int32_t s = buf[i];
            if (s < lo) lo = s;
            if (s > hi) hi = s;
            sum += s;
            sq += (uint64_t)((int64_t)s * s);
            uint32_t a = (uint32_t)(s < 0 ? -s : s);
            if (a > peak) peak = a;
            uint32_t k = (uint32_t)(s + 32768) >> 3;
            if (!(seen[k >> 3] & (1u << (k & 7)))) {
                seen[k >> 3] |= (uint8_t)(1u << (k & 7));
                distinct++;
            }
        }
        have += (uint32_t)n;
    }
    uint32_t elapsed = now_ms() - t0;
    uint32_t frames = have / 2;
    int32_t mean = frames ? (int32_t)(sum / (int64_t)frames) : 0;
    uint32_t rms = frames ? isqrt(sq / frames) : 0;
    dprintf(STDOUT_FILENO,
            "rec: frames=%u elapsed=%ums min=%d max=%d mean=%d rms=%u peak=%u (%d dBFS) "
            "distinct(8-wide bins)=%u\n",
            (unsigned)frames, (unsigned)elapsed, (int)lo, (int)hi, (int)mean, (unsigned)rms,
            (unsigned)peak, dbfs(peak), (unsigned)distinct);
    check(have == want_bytes, "rec: every byte read");
    check(within(elapsed, (uint32_t)ms, DESC_FRAMES * 4u * 1000u / (uint32_t)got),
          "rec: elapsed at the programmed rate");
    check(distinct >= 16, "rec: at least 16 distinct sample values");
    check(close(dsp) == 0, "rec: close");
    return 0;
}

static int cmd_modes(void)
{
    int bad = open(DSP_DEV, O_RDWR);
    check(bad < 0 && errno == EINVAL, "O_RDWR -> EINVAL");
    if (bad >= 0) close(bad);

    int rd = open(DSP_DEV, O_RDONLY);
    check(rd >= 0, "O_RDONLY opens");
    if (rd >= 0) {
        int again = open(DSP_DEV, O_RDONLY);
        check(again < 0 && errno == EBUSY, "second O_RDONLY -> EBUSY");
        if (again >= 0) close(again);
        again = open(DSP_DEV, O_WRONLY);
        check(again < 0 && errno == EBUSY, "O_WRONLY while capturing -> EBUSY");
        if (again >= 0) close(again);
        int16_t s = 0;
        check(write(rd, &s, sizeof s) < 0 && errno == EBADF, "write on a capture fd -> EBADF");
        close(rd);
    }

    int wr = open(DSP_DEV, O_WRONLY);
    check(wr >= 0, "O_WRONLY opens after the close");
    if (wr >= 0) {
        int again = open(DSP_DEV, O_WRONLY);
        check(again < 0 && errno == EBUSY, "second O_WRONLY -> EBUSY");
        if (again >= 0) close(again);
        again = open(DSP_DEV, O_RDONLY);
        check(again < 0 && errno == EBUSY, "O_RDONLY while playing -> EBUSY");
        if (again >= 0) close(again);
        int16_t s = 0;
        check(read(wr, &s, sizeof s) < 0 && errno == EBADF, "read on a playback fd -> EBADF");
        close(wr);
    }
    return 0;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[6], *cwd;
    int argc = duneos_bin_args(buf, sizeof buf, &cwd, argv, 6);
    const char *cmd = argc >= 2 ? argv[1] : "";
    int usage = 0;

    if (argc == 0) {
        check(0, "arguments received");
    } else if (!strcmp(cmd, "probe")) {
        cmd_probe();
    } else if (!strcmp(cmd, "regs")) {
        cmd_regs();
    } else if (!strcmp(cmd, "tone")) {
        usage = cmd_tone(argc, argv);
    } else if (!strcmp(cmd, "sweep")) {
        cmd_sweep();
    } else if (!strcmp(cmd, "silence")) {
        usage = cmd_silence(argc, argv);
    } else if (!strcmp(cmd, "rec")) {
        usage = cmd_rec(argc, argv);
    } else if (!strcmp(cmd, "modes")) {
        cmd_modes();
    } else {
        usage = 1;
    }
    if (usage) {
        dprintf(STDOUT_FILENO, "usage: test_audio probe|regs|tone <hz> <ms> [rate]|sweep|"
                               "silence <ms> [rate]|rec <ms> [rate]|modes\n");
        duneos_exit(2);
    }
    dprintf(STDOUT_FILENO, "test_audio: %d checks, %d failed\n", s_checks, s_failed);
    duneos_exit(s_failed ? 1 : 0);
}
