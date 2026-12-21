/*
 * AUDIO-01 — /dev/dsp parameter negotiation, from the SHIPPED pcm_params.c.
 *
 * OSS writes the value in force back through the argument; a request outside
 * what the device does is clamped, never refused. The ioctl numbers are
 * Linux's, pinned below, and arrive through the devfs callback's `int cmd`.
 */

#include "pcm_params.h"
#include "pcm_codec.h"
#include "duneos/soundcard.h"
#include "tassert.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>

static_assert((unsigned)SNDCTL_DSP_RESET    == 0x00005000u, "Linux SNDCTL_DSP_RESET");
static_assert((unsigned)SNDCTL_DSP_SYNC     == 0x00005001u, "Linux SNDCTL_DSP_SYNC");
static_assert((unsigned)SNDCTL_DSP_SPEED    == 0xC0045002u, "Linux SNDCTL_DSP_SPEED");
static_assert((unsigned)SNDCTL_DSP_SETFMT   == 0xC0045005u, "Linux SNDCTL_DSP_SETFMT");
static_assert((unsigned)SNDCTL_DSP_CHANNELS == 0xC0045006u, "Linux SNDCTL_DSP_CHANNELS");
static_assert(AFMT_QUERY  == 0x00000000, "Linux AFMT_QUERY");
static_assert(AFMT_S16_LE == 0x00000010, "Linux AFMT_S16_LE");
static_assert(PCM_RING_BYTES(PCM_CHANNELS_MAX) < PCM_OPEN_BUDGET_BYTES,
              "the stereo ring fits the open-time budget");

static int ioctl_int(pcm_params_t *p, int cmd, int in, int *out, pcm_action_t *act)
{
    int v = in;
    int rc = pcm_params_ioctl(p, cmd, &v, act);
    *out = v;
    return rc;
}

static void test_defaults(void)
{
    pcm_params_t p;
    pcm_params_default(&p);
    CHECK_INT(p.rate, 8000);
    CHECK_INT(p.fmt, AFMT_S16_LE);
    CHECK_INT(p.channels, 1);
}

static void test_speed(void)
{
    static const struct { int req, want; } cases[] = {
        { 8000, 8000 }, { 22050, 22050 }, { 48000, 48000 }, { 16000, 16000 },
        { 4000, 8000 }, { 96000, 48000 }, { 0, 8000 }, { -1, 8000 },
        { 7999, 8000 }, { 48001, 48000 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        pcm_params_t p;
        pcm_action_t act;
        int out;
        pcm_params_default(&p);
        CHECK_INT(ioctl_int(&p, SNDCTL_DSP_SPEED, cases[i].req, &out, &act), 0);
        CHECK_INT(out, cases[i].want);
        CHECK_INT(p.rate, cases[i].want);
        CHECK_INT(act, cases[i].want == 8000 ? PCM_ACT_NONE : PCM_ACT_RECONFIG);
    }
}

static void test_setfmt(void)
{
    pcm_params_t p;
    pcm_action_t act;
    int out;
    pcm_params_default(&p);

    CHECK_INT(ioctl_int(&p, SNDCTL_DSP_SETFMT, AFMT_S16_LE, &out, &act), 0);
    CHECK_INT(out, AFMT_S16_LE);
    CHECK_INT(act, PCM_ACT_NONE);

    CHECK_INT(ioctl_int(&p, SNDCTL_DSP_SETFMT, AFMT_QUERY, &out, &act), 0);
    CHECK_INT(out, p.fmt);
    CHECK_INT(out, AFMT_S16_LE);

    static const int others[] = { 0x08 /* U8 */, 0x20 /* S16_BE */, 0x01,
                                  0x1000, -1 };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        CHECK_INT(ioctl_int(&p, SNDCTL_DSP_SETFMT, others[i], &out, &act), 0);
        CHECK_INT(out, AFMT_S16_LE);
        CHECK_INT(p.fmt, AFMT_S16_LE);
        CHECK_INT(act, PCM_ACT_NONE);
    }
}

static void test_channels(void)
{
    static const struct { int req, want; } cases[] = {
        { 1, 1 }, { 2, 2 }, { 0, 1 }, { 6, 2 }, { -3, 1 }, { 3, 2 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        pcm_params_t p;
        pcm_action_t act;
        int out;
        pcm_params_default(&p);
        CHECK_INT(ioctl_int(&p, SNDCTL_DSP_CHANNELS, cases[i].req, &out, &act), 0);
        CHECK_INT(out, cases[i].want);
        CHECK_INT(p.channels, cases[i].want);
        CHECK_INT(act, cases[i].want == 1 ? PCM_ACT_NONE : PCM_ACT_RECONFIG);
    }
}

static void test_reset_sync(void)
{
    pcm_params_t p;
    pcm_action_t act;
    pcm_params_default(&p);
    CHECK_INT(pcm_params_ioctl(&p, SNDCTL_DSP_RESET, NULL, &act), 0);
    CHECK_INT(act, PCM_ACT_RESET);
    CHECK_INT(pcm_params_ioctl(&p, SNDCTL_DSP_SYNC, NULL, &act), 0);
    CHECK_INT(act, PCM_ACT_SYNC);
}

static void test_rejections(void)
{
    pcm_params_t p;
    pcm_action_t act;
    int v = 0;
    pcm_params_default(&p);

    static const int unknown[] = { 0, 1, 0x5002, 0x00005003, (int)0xC0045003u,
                                   (int)0x80045002u, (int)0xC0085002u, -1 };
    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++) {
        CHECK_INT(pcm_params_ioctl(&p, unknown[i], &v, &act), -ENOTTY);
        CHECK_INT(act, PCM_ACT_NONE);
    }

    static const int with_arg[] = { SNDCTL_DSP_SPEED, SNDCTL_DSP_SETFMT,
                                    SNDCTL_DSP_CHANNELS };
    for (size_t i = 0; i < sizeof(with_arg) / sizeof(with_arg[0]); i++) {
        CHECK_INT(pcm_params_ioctl(&p, with_arg[i], NULL, &act), -EFAULT);
        CHECK_INT(act, PCM_ACT_NONE);
    }
    CHECK_INT(p.rate, 8000);
    CHECK_INT(p.channels, 1);
}

/* The devfs callback takes `int cmd`; the numbers do not fit a positive int.
 * Dispatch must still match whether the caller wrote the macro or the
 * unsigned value an app's `unsigned long request` carried. */
static void test_dispatch_through_int(void)
{
    static const unsigned long as_passed[] = { 0xC0045002ul, 0xC0045005ul,
                                               0xC0045006ul };
    static const int want[] = { 16000, AFMT_S16_LE, 2 };
    static const int in[]   = { 16000, AFMT_S16_LE, 2 };
    for (size_t i = 0; i < 3; i++) {
        pcm_params_t p;
        pcm_action_t act;
        int out;
        pcm_params_default(&p);
        int cmd = (int)(unsigned)as_passed[i];
        CHECK(cmd < 0);
        CHECK_INT(ioctl_int(&p, cmd, in[i], &out, &act), 0);
        CHECK_INT(out, want[i]);
    }
}

/* Codec boards (ADR 049 addendum): which access modes open. */
static void test_access_modes(void)
{
    pcm_dir_t dir = PCM_DIR_CAPTURE;
    CHECK_INT(pcm_open_dir(O_WRONLY, false, &dir), 0);
    CHECK_INT(dir, PCM_DIR_PLAYBACK);
    CHECK_INT(pcm_open_dir(O_WRONLY, true, &dir), 0);
    CHECK_INT(dir, PCM_DIR_PLAYBACK);
    CHECK_INT(pcm_open_dir(O_RDONLY, false, &dir), -EINVAL);
    CHECK_INT(pcm_open_dir(O_RDONLY, true, &dir), 0);
    CHECK_INT(dir, PCM_DIR_CAPTURE);
    CHECK_INT(pcm_open_dir(O_RDWR, false, &dir), -EINVAL);
    CHECK_INT(pcm_open_dir(O_RDWR, true, &dir), -EINVAL);
    CHECK_INT(pcm_open_dir(O_WRONLY | O_CREAT | O_TRUNC, true, &dir), 0);
    CHECK_INT(pcm_open_dir(O_RDONLY | O_NONBLOCK, true, &dir), 0);
}

/* Q4: every rate in 8000..48000 is accepted as asked, so a codec board writes
 * back what was requested, not a snapped rate. */
static void test_rate_is_written_back_as_asked(void)
{
    static const int rates[] = { 8000, 11025, 12345, 16000, 22050, 32000, 44100, 48000 };
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        pcm_params_t p;
        pcm_action_t act;
        int out;
        pcm_params_default(&p);
        CHECK_INT(ioctl_int(&p, SNDCTL_DSP_SPEED, rates[i], &out, &act), 0);
        CHECK_INT(out, rates[i]);
    }
}

/* The PA is high only between the first write of a playback stream and the
 * moment its clock is about to stop. */
static void test_pa_sequencer(void)
{
    pa_seq_t s = { false };
    CHECK_INT(pa_seq_event(&s, PA_EV_STOPPING, PCM_DIR_PLAYBACK), PA_NONE);
    CHECK_INT(pa_seq_event(&s, PA_EV_WRITTEN, PCM_DIR_PLAYBACK), PA_RAISE);
    CHECK(s.high);
    CHECK_INT(pa_seq_event(&s, PA_EV_WRITTEN, PCM_DIR_PLAYBACK), PA_NONE);
    CHECK_INT(pa_seq_event(&s, PA_EV_STOPPING, PCM_DIR_PLAYBACK), PA_DROP);
    CHECK(!s.high);
    CHECK_INT(pa_seq_event(&s, PA_EV_STOPPING, PCM_DIR_PLAYBACK), PA_NONE);
    /* reset, then the next write restarts the stream: raised again */
    CHECK_INT(pa_seq_event(&s, PA_EV_WRITTEN, PCM_DIR_PLAYBACK), PA_RAISE);
    CHECK_INT(pa_seq_event(&s, PA_EV_STOPPING, PCM_DIR_PLAYBACK), PA_DROP);

    pa_seq_t c = { false };
    CHECK_INT(pa_seq_event(&c, PA_EV_WRITTEN, PCM_DIR_CAPTURE), PA_NONE);
    CHECK(!c.high);
    CHECK_INT(pa_seq_event(&c, PA_EV_STOPPING, PCM_DIR_CAPTURE), PA_NONE);
}

int main(void)
{
    test_access_modes();
    test_rate_is_written_back_as_asked();
    test_pa_sequencer();
    test_defaults();
    test_speed();
    test_setfmt();
    test_channels();
    test_reset_sync();
    test_rejections();
    test_dispatch_through_int();
    return t_report("test_pcm_params");
}
