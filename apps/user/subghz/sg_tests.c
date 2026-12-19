/*
 * subghz — the headless board checks: `run subghz selftest | noisetest | txtest`.
 *
 * selftest drives GDO2 through the chip and records it; noisetest receives for
 * ten seconds with no signal, the app draining; txtest keys 5000 samples out
 * and times them, then asks for a frequency outside the chip's bands, which must
 * be refused with nothing sent.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "duneos/lirc_ioctl.h"
#include "sg.h"

#define TX_POWER_LOWEST_433 0x12

#define SELFTEST_FILE         DUNEOS_SUBGHZ_DIR "/selftest.sub"
#define SELFTEST_FREQ_HZ      433920000u
#define SELFTEST_TOGGLES      20
#define SELFTEST_HALF_MIN_US  2000u
#define SELFTEST_HALF_MAX_US  20000u
#define SELFTEST_HALF_STEP_US 4093u
#define SELFTEST_TOLERANCE_US 1000
#define SELFTEST_MATCH_MIN    18
#define SELFTEST_SETTLE_US    100000u
#define SELFTEST_TAIL_US      100000u

#define NOISETEST_SECONDS     10
#define TXTEST_SAMPLES        5000
#define TXTEST_TOLERANCE_PCT  1
#define TXTEST_OUT_OF_BAND_HZ 500000000u

static int save_selftest(size_t n)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) return -ENOMEM;
    m->frequency_hz = SELFTEST_FREQ_HZ;
    m->preset = PRESET_DEFAULT;
    m->is_raw = true;
    strcpy(m->protocol, "RAW");
    int rc = sg_save_path(SELFTEST_FILE, m, n);
    free(m);
    return rc;
}

/* ----- headless checks --------------------------------------------------- */

static uint32_t selftest_half_us(int i)
{
    return SELFTEST_HALF_MIN_US +
           ((uint32_t)i * SELFTEST_HALF_STEP_US) %
               (SELFTEST_HALF_MAX_US - SELFTEST_HALF_MIN_US + 1u);
}

static int selftest_fail(const char *reason, int rc)
{
    sg_say("selftest: FAIL %s (%d)\r\n", reason, rc);
    return 1;
}

static int abs_i32(int32_t v)
{
    return v < 0 ? -(int)v : (int)v;
}

/* Re-reads the saved file and checks it parses as a replayable RAW capture of
 * `n` samples. */
static int selftest_verify(size_t n)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) return -ENOMEM;
    size_t got = 0;
    int rc = sg_read_path(SELFTEST_FILE, m, &got);
    bool ok = rc == 0 && m->is_raw && m->replayable && got == n;
    free(m);
    if (rc < 0) return rc;
    return ok ? 0 : -EILSEQ;
}

/* Drives GDO2 through the chip: SELFTEST_TOGGLES edges, each stamped when the
 * write returned, then one more stamp for the end of the last half-period. */
static int selftest_drive(rx_t *rx, uint32_t *ts)
{
    int rc = cc1101_force_gdo2(&rx->radio, 0);
    if (rc < 0) return rc;
    usleep(SELFTEST_SETTLE_US);
    rx_drain(rx);
    sub_cap_init(&rx->cap, g_b->samples, SUB_MAX_SAMPLES);

    for (int i = 0; i < SELFTEST_TOGGLES; i++) {
        rc = cc1101_force_gdo2(&rx->radio, (i % 2) == 0);
        if (rc < 0) return rc;
        ts[i] = sg_now_us();
        usleep(selftest_half_us(i));
    }
    ts[SELFTEST_TOGGLES] = sg_now_us();
    usleep(SELFTEST_TAIL_US);
    rx_drain(rx);
    return 0;
}

/* Run k lies between toggle k and k+1, and the first toggle raises the line:
 * even runs are pulses. */
static int selftest_match(size_t n, const uint32_t *ts)
{
    int matched = 0;
    for (int i = 0; i < SELFTEST_TOGGLES && (size_t)i < n; i++) {
        bool pulse_ok = (g_b->samples[i] > 0) == ((i % 2) == 0);
        int diff = abs_i32(g_b->samples[i]) - (int)(ts[i + 1] - ts[i]);
        if (pulse_ok && abs_i32(diff) <= SELFTEST_TOLERANCE_US) matched++;
    }
    return matched;
}

int sg_selftest(void)
{
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) return selftest_fail("memory", -ENOMEM);
    const char *stage = "";
    int rc = rx_begin(rx, SELFTEST_FREQ_HZ, PRESET_DEFAULT, &stage);
    if (rc < 0) { free(rx); return selftest_fail(stage, rc); }

#ifdef DUNEOS_IR_DEV
    int remote = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (remote < 0) {
        rc = sg_neg_errno();
        rx_end(rx);
        free(rx);
        return selftest_fail("lirc0 open beside lirc1", rc);
    }
#endif

    uint32_t ts[SELFTEST_TOGGLES + 1];
    rc = selftest_drive(rx, ts);
    size_t n = sub_cap_finish(&rx->cap);
    int matched = rc == 0 ? selftest_match(n, ts) : 0;

    rx_end(rx);
    free(rx);
#ifdef DUNEOS_IR_DEV
    close(remote);
#endif
    if (rc < 0) return selftest_fail("force gdo2", rc);

    if ((rc = sg_make_dir()) < 0) return selftest_fail("mkdir", rc);
    if ((rc = save_selftest(n)) < 0)
        return selftest_fail("save", rc);
    if ((rc = selftest_verify(n)) < 0) return selftest_fail("re-read", rc);
    if (matched < SELFTEST_MATCH_MIN) {
        sg_say("selftest: FAIL matched=%d of %d runs=%u\r\n", matched, SELFTEST_TOGGLES,
            (unsigned)n);
        return 1;
    }
    sg_say("selftest: ok runs=%u matched=%d file=%s\r\n", (unsigned)n, matched, SELFTEST_FILE);
    return 0;
}

/* Ten seconds of receive at 433.92 MHz OOK650 with no signal, the app draining
 * every 20 ms and the RSSI gate off: the kernel ring must hold the slicer's
 * noise with room to spare. */
int sg_noisetest(void)
{
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) { sg_say("noisetest: FAIL memory\r\n"); return 1; }
    const char *stage = "";
    int rc = rx_begin(rx, SELFTEST_FREQ_HZ, PRESET_DEFAULT, &stage);
    if (rc < 0) {
        free(rx);
        sg_say("noisetest: FAIL %s (%d)\r\n", stage, rc);
        return 1;
    }
    uint32_t start = sg_now_us();
    uint32_t end = start + (uint32_t)NOISETEST_SECONDS * US_PER_S;
    uint32_t w[DRAIN_WORDS];
    while ((int32_t)(end - sg_now_us()) > 0) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(rx->fd, &rf);
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        select(rx->fd + 1, &rf, NULL, NULL, &tv);
        for (;;) {
            ssize_t got = read(rx->fd, w, sizeof(w));
            if (got <= 0) break;
            size_t n = (size_t)got / sizeof(w[0]);
            rx->words += (unsigned)n;
            for (size_t i = 0; i < n; i++)
                if (LIRC_IS_OVERFLOW(w[i])) rx->ring_overflows++;
        }
    }
    uint32_t elapsed = sg_now_us() - start;
    unsigned overflows = rx->ring_overflows, words = rx->words;
    rx_end(rx);
    free(rx);
    sg_say("noisetest: %s overflows=%u words=%u edges_per_s=%lu\r\n",
        overflows == 0 ? "ok" : "FAIL", overflows, words,
        (unsigned long)((uint64_t)words * US_PER_S / (elapsed ? elapsed : 1)));
    return overflows == 0 ? 0 : 1;
}

/* A blocking transmission of 5000 samples at the lowest PATABLE power, timed
 * around the write; then a frequency outside the chip's bands, which must be
 * refused with nothing sent. */
int sg_txtest(void)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) { sg_say("txtest: FAIL memory\r\n"); return 1; }
    m->frequency_hz = SELFTEST_FREQ_HZ;
    m->preset       = PRESET_DEFAULT;
    m->is_raw       = true;
    strcpy(m->protocol, "RAW");

    uint64_t total = 0;
    for (int i = 0; i < TXTEST_SAMPLES; i++) {
        int32_t d = 200 + (i * 37) % 600;
        g_b->samples[i] = (i % 2 == 0) ? d : -d;
        total += (uint64_t)d;
    }
    const char *stage = "";
    uint32_t sent = 0;
    int rc = sg_transmit(m, TXTEST_SAMPLES, TX_POWER_LOWEST_433, &stage, &sent);
    if (rc < 0) { sg_say("txtest: FAIL %s (%d)\r\n", stage, rc); free(m); return 1; }
    int64_t diff = (int64_t)sent - (int64_t)total;
    if (diff < 0) diff = -diff;
    bool timing_ok = diff * 100 <= (int64_t)total * TXTEST_TOLERANCE_PCT;

    m->frequency_hz = TXTEST_OUT_OF_BAND_HZ;
    int rc2 = sg_transmit(m, TXTEST_SAMPLES, TX_POWER_LOWEST_433, &stage, NULL);
    free(m);
    bool refused = rc2 == -EINVAL;
    sg_say("txtest: %s samples=%d expected_us=%lu measured_us=%lu out_of_band=%d\r\n",
        (timing_ok && refused) ? "ok" : "FAIL", TXTEST_SAMPLES, (unsigned long)total,
        (unsigned long)sent, rc2);
    return (timing_ok && refused) ? 0 : 1;
}
