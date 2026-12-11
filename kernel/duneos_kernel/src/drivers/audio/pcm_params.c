#include "pcm_params.h"
#include "duneos/soundcard.h"

#include <errno.h>
#include <stddef.h>

void pcm_params_default(pcm_params_t *p)
{
    p->rate     = PCM_RATE_MIN;
    p->fmt      = AFMT_S16_LE;
    p->channels = 1;
}

static uint32_t clamp_rate(int req)
{
    if (req < (int)PCM_RATE_MIN) return PCM_RATE_MIN;
    if (req > (int)PCM_RATE_MAX) return PCM_RATE_MAX;
    return (uint32_t)req;
}

static uint32_t clamp_channels(int req)
{
    if (req < 1) return 1;
    if (req > (int)PCM_CHANNELS_MAX) return PCM_CHANNELS_MAX;
    return (uint32_t)req;
}

int pcm_params_ioctl(pcm_params_t *p, int cmd, void *arg, pcm_action_t *act)
{
    int *val = arg;
    *act = PCM_ACT_NONE;

    switch (cmd) {
    case SNDCTL_DSP_RESET:
        *act = PCM_ACT_RESET;
        return 0;
    case SNDCTL_DSP_SYNC:
        *act = PCM_ACT_SYNC;
        return 0;
    case SNDCTL_DSP_SPEED: {
        if (!val) return -EFAULT;
        uint32_t rate = clamp_rate(*val);
        if (rate != p->rate) *act = PCM_ACT_RECONFIG;
        p->rate = rate;
        *val = (int)rate;
        return 0;
    }
    case SNDCTL_DSP_SETFMT:
        if (!val) return -EFAULT;
        if (*val != AFMT_QUERY) p->fmt = AFMT_S16_LE;
        *val = (int)p->fmt;
        return 0;
    case SNDCTL_DSP_CHANNELS: {
        if (!val) return -EFAULT;
        uint32_t ch = clamp_channels(*val);
        if (ch != p->channels) *act = PCM_ACT_RECONFIG;
        p->channels = ch;
        *val = (int)ch;
        return 0;
    }
    default:
        return -ENOTTY;
    }
}
