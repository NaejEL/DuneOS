/*
 * /dev/dsp — OSS-shaped I2S playback (ADR 049).
 *
 * One opener at a time. Nothing is allocated at boot: the I2S channel and its
 * DMA ring are taken on open() and given back on close(), so a board pays for
 * audio only while something plays.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_i2s.h"
#include "duneos/pm.h"
#include "duneos/soundcard.h"
#include "pcm_params.h"
#include "board_config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>

#ifdef DUNEOS_AUDIO_CODEC_ES8311
#include "codec_es8311.h"
#include "pcm_codec.h"
#endif

#ifndef O_ACCMODE
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

_Static_assert(PCM_RING_BYTES(PCM_CHANNELS_MAX) < PCM_OPEN_BUDGET_BYTES,
               "the stereo DMA ring alone must fit the open-time budget");

static bool         s_busy;
static int          s_pm = -1;
static pcm_params_t s_params;

#ifdef DUNEOS_AUDIO_CODEC_ES8311
static pcm_dir_t s_dir;
static pa_seq_t  s_pa;
static int       s_probe_rc;

static void pa_event(pa_event_t ev)
{
    pa_action_t act = pa_seq_event(&s_pa, ev, s_dir);
    if (act != PA_NONE) codec_pa_set(act == PA_RAISE);
}

static int codec_stream_open(const duneos_hal_i2s_config_t *cfg)
{
    int rc = s_dir == PCM_DIR_CAPTURE ? duneos_hal_i2s_open_capture(cfg)
                                      : duneos_hal_i2s_open(cfg);
    if (rc < 0) return rc;
    rc = duneos_hal_i2s_start();
    if (rc == 0)
        rc = codec_es8311_open(s_dir == PCM_DIR_CAPTURE ? ES8311_CAPTURE : ES8311_PLAYBACK,
                               cfg->rate_hz);
    if (rc < 0) duneos_hal_i2s_close();
    return rc;
}

static int codec_reconfig(const pcm_params_t *next)
{
    pa_event(PA_EV_STOPPING);
    int rc = duneos_hal_i2s_set_format(next->rate, next->channels);
    if (rc < 0) return rc;
    rc = duneos_hal_i2s_start();
    if (rc == 0 && next->rate != s_params.rate) rc = codec_es8311_set_rate(next->rate);
    return rc;
}
#endif

static int fail(int neg_errno)
{
    errno = -neg_errno;
    return -1;
}

static int dsp_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    pcm_dir_t dir;
    int mode_rc = pcm_open_dir(flags, true, &dir);
    if (mode_rc < 0) return fail(mode_rc);
    if (s_probe_rc < 0) return fail(s_probe_rc);
#else
    if ((flags & O_ACCMODE) != O_WRONLY) return fail(-EINVAL);
#endif
    if (__atomic_exchange_n(&s_busy, true, __ATOMIC_ACQ_REL)) return fail(-EBUSY);

    pcm_params_default(&s_params);
    const duneos_hal_i2s_config_t cfg = {
        .bclk_pin      = DUNEOS_AUDIO_BCLK_PIN,
        .ws_pin        = DUNEOS_AUDIO_WS_PIN,
        .dout_pin      = DUNEOS_AUDIO_DOUT_PIN,
        .rate_hz       = s_params.rate,
        .channels      = s_params.channels,
        .dma_desc_num  = PCM_RING_DESCS,
        .dma_frame_num = PCM_DESC_FRAMES,
        .budget_bytes  = PCM_OPEN_BUDGET_BYTES,
    };
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    s_dir = dir;
    s_pa.high = false;
    int rc = codec_stream_open(&cfg);
#else
    int rc = duneos_hal_i2s_open(&cfg);
#endif
    if (rc < 0) {
        __atomic_store_n(&s_busy, false, __ATOMIC_RELEASE);
        return fail(rc);
    }
    /* A playing board must not deep-sleep under the music (ADR 067). */
    s_pm = duneos_pm_open("dsp");
    duneos_pm_acquire(s_pm, PM_LOCK_CPU);
    return 0;
}

static int dsp_close(duneos_devfd_t *fd)
{
    (void)fd;
    int rc = duneos_hal_i2s_drain();
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    pa_event(PA_EV_STOPPING);
    codec_es8311_close();
#endif
    int crc = duneos_hal_i2s_close();
    duneos_pm_close(s_pm);
    s_pm = -1;
    /* The HAL still holds the channel: a later open() would only hit -EBUSY
     * there, so keep the device busy rather than lie about it. */
    if (crc < 0) return fail(crc);
    __atomic_store_n(&s_busy, false, __ATOMIC_RELEASE);
    return rc < 0 ? fail(rc) : 0;
}

static ssize_t dsp_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    if (len == 0) return 0;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    if (s_dir != PCM_DIR_PLAYBACK) return fail(-EBADF);
#endif
    int n = duneos_hal_i2s_write(buf, len);
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    if (n > 0) pa_event(PA_EV_WRITTEN);
#endif
    return n < 0 ? fail(n) : n;
}

#ifdef DUNEOS_AUDIO_CODEC_ES8311
static ssize_t dsp_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd;
    if (s_dir != PCM_DIR_CAPTURE) return fail(-EBADF);
    if (len == 0) return 0;
    int n = duneos_hal_i2s_read(buf, len);
    return n < 0 ? fail(n) : n;
}
#endif

static int *value_arg(int cmd, void *arg)
{
    switch (cmd) {
    case SNDCTL_DSP_SPEED:
    case SNDCTL_DSP_SETFMT:
    case SNDCTL_DSP_CHANNELS:
        return arg;
    default:
        return NULL;
    }
}

static int in_force(int cmd)
{
    switch (cmd) {
    case SNDCTL_DSP_SPEED:  return (int)s_params.rate;
    case SNDCTL_DSP_SETFMT: return (int)s_params.fmt;
    default:                return (int)s_params.channels;
    }
}

static int dsp_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    /* Negotiate on a copy: OSS writes back the value in force, and until
     * the HAL has accepted it the negotiated value is not in force. */
    int *user = value_arg(cmd, arg);
    int val = user ? *user : 0;
    pcm_params_t next = s_params;
    pcm_action_t act;
    int rc = pcm_params_ioctl(&next, cmd, user ? (void *)&val : arg, &act);
    if (rc < 0) return fail(rc);

    switch (act) {
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    case PCM_ACT_RESET:    pa_event(PA_EV_STOPPING); rc = duneos_hal_i2s_stop(); break;
#else
    case PCM_ACT_RESET:    rc = duneos_hal_i2s_stop();  break;
#endif
    case PCM_ACT_SYNC:     rc = duneos_hal_i2s_drain(); break;
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    case PCM_ACT_RECONFIG: rc = codec_reconfig(&next); break;
#else
    case PCM_ACT_RECONFIG: rc = duneos_hal_i2s_set_format(next.rate, next.channels); break;
#endif
    case PCM_ACT_NONE:     break;
    }
    if (rc < 0) {
        if (user) *user = in_force(cmd);
        return fail(rc);
    }
    s_params = next;
    if (user) *user = val;
    return 0;
}

static const duneos_dev_driver_t s_drv_dsp = {
    .name  = "dsp",
    .open  = dsp_open,
    .close = dsp_close,
    .write = dsp_write,
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    .read  = dsp_read,
#endif
    .ioctl = dsp_ioctl,
};

void drv_i2s_register(void)
{
#ifdef DUNEOS_AUDIO_CODEC_ES8311
    codec_pa_init();
    s_probe_rc = codec_es8311_probe();
#endif
    duneos_dev_register(&s_drv_dsp);
}

DUNEOS_DRIVER_REGISTER(5, drv_i2s_register);
