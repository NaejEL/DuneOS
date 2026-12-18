/*
 * libinput_fd — the fd side of libinput: open, query, read, translate.
 *
 * Separate TU so the core stays host-compilable (duneos/input.h).
 */

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/select.h>

#include "duneos/input.h"
#include "duneos/libdune.h"

#ifndef DUNEOS_INPUT_DEV
/* boardgen emits DUNEOS_INPUT_DEV only for a board declaring an input source.
 * The SDK must build and behave with it absent, so name the path the kernel
 * uses and let open() fail honestly on a board that has no such device. */
#define DUNEOS_INPUT_DEV "/dev/input/event0"
#endif

/* A pref read costs a file read and a transient heap block, so it is skipped
 * when the topology has nothing for it to change. A failure keeps the board
 * value. */
static void apply_stored_prefs(input_topology_t *topo)
{
    char invert[8] = "";
    char ms[8] = "";
    if (topo->n_axes > 0 &&
        duneos_pref_get("input.encoder_invert", invert, sizeof(invert)) != 0)
        invert[0] = '\0';
    if (duneos_input_has_long_key(topo) &&
        duneos_pref_get("input.long_ms", ms, sizeof(ms)) != 0)
        ms[0] = '\0';
    duneos_input_apply_prefs(topo, invert, ms);
}

int duneos_input_open(duneos_input_t *in)
{
    if (!in) return -1;
    memset(in, 0, sizeof(*in));
    in->fd = open(DUNEOS_INPUT_DEV, O_RDONLY);
    if (in->fd < 0) return -1;

    /* A kernel built without the input driver answers ENOTTY. memset above
     * already left the empty map, which is the correct answer: nothing
     * translates, and no caller has to special-case the board. */
    if (ioctl(in->fd, INPUT_GET_TOPOLOGY, &in->topo) != 0 ||
        in->topo.version != INPUT_TOPOLOGY_VERSION) {
        memset(&in->topo, 0, sizeof(in->topo));
    }
    apply_stored_prefs(&in->topo);

#ifndef DUNEOS_INPUT_NO_TOUCH
    /* A touchscreen whose controller did not answer at boot is not a
     * touchscreen: drop the flag so no hint names a gesture that cannot happen. */
    if (in->topo.flags & INPUT_TOPO_TOUCH) {
        if (ioctl(in->fd, INPUT_GET_ABSINFO, &in->abs) == 0)
            duneos_input_set_abs(&in->st, &in->abs);
        else
            in->topo.flags &= (uint16_t)~INPUT_TOPO_TOUCH;
    }
#endif
    return 0;
}

int duneos_input_board_topology(const duneos_input_t *in, input_topology_t *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!in || in->fd < 0) return -1;
    if (ioctl(in->fd, INPUT_GET_TOPOLOGY, out) != 0 ||
        out->version != INPUT_TOPOLOGY_VERSION) {
        memset(out, 0, sizeof(*out));
        return -1;
    }
    return 0;
}

void duneos_input_close(duneos_input_t *in)
{
    if (!in || in->fd < 0) return;
    close(in->fd);
    in->fd = -1;
}

int duneos_input_fd(const duneos_input_t *in)
{
    return in ? in->fd : -1;
}

int duneos_input_read(duneos_input_t *in, duneos_intent_t *out, int max_out)
{
    if (!in || in->fd < 0 || !out || max_out <= 0) return -1;

    input_event_t ev;
    if (read(in->fd, &ev, sizeof(ev)) != (int)sizeof(ev)) return -1;

    return duneos_input_translate(&in->topo, &in->st, &ev, out, max_out);
}

#ifndef DUNEOS_INPUT_NO_TOUCH
int duneos_input_read_ptr(duneos_input_t *in, duneos_intent_t *out, int max_out,
                          duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    if (n_ptr) *n_ptr = 0;
    if (!in || in->fd < 0 || !out || max_out <= 0 || !n_ptr) return -1;

    input_event_t ev;
    if (read(in->fd, &ev, sizeof(ev)) != (int)sizeof(ev)) return -1;

    return duneos_input_translate_ptr(&in->topo, &in->st, &ev, out, max_out,
                                      ptr, max_ptr, n_ptr);
}
#endif

/*
 * A select() whose failure cannot make a caller's loop spin. esp_vfs_select
 * fails at once (EINTR) when its VFS refuses the registration, so a loop that
 * reads "<= 0" as "timeout, go round again" runs flat out at its own priority
 * and starves IDLE: the task watchdog resets the board (TWDT-01). On an error
 * this waits out the timeout the caller asked for, so the loop keeps its
 * cadence and yields.
 */
extern int usleep(unsigned int usec);

int duneos_input_select(int nfds, fd_set *rfds, struct timeval *tv)
{
    int rc = select(nfds, rfds, NULL, NULL, tv);
    if (rc < 0) {
        long us = tv ? (long)tv->tv_sec * 1000000L + (long)tv->tv_usec : 100000L;
        usleep((unsigned int)(us > 0 ? us : 1000));
    }
    return rc;
}
