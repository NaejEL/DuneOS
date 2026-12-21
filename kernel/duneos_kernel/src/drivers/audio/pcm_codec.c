#include "pcm_codec.h"

#include <errno.h>
#include <fcntl.h>

#ifndef O_ACCMODE
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

int pcm_open_dir(int flags, bool has_capture, pcm_dir_t *dir)
{
    switch (flags & O_ACCMODE) {
    case O_WRONLY:
        *dir = PCM_DIR_PLAYBACK;
        return 0;
    case O_RDONLY:
        if (!has_capture) return -EINVAL;
        *dir = PCM_DIR_CAPTURE;
        return 0;
    default:
        return -EINVAL;
    }
}

pa_action_t pa_seq_event(pa_seq_t *s, pa_event_t ev, pcm_dir_t dir)
{
    if (ev == PA_EV_WRITTEN) {
        if (dir != PCM_DIR_PLAYBACK || s->high) return PA_NONE;
        s->high = true;
        return PA_RAISE;
    }
    if (!s->high) return PA_NONE;
    s->high = false;
    return PA_DROP;
}
