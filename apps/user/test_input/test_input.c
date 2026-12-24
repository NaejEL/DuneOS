/*
 * test_input — presses keys without a person, for the headless board runs
 * (tests/board/bench-fix-01.yaml). Test only: no release image ships it.
 *
 *   run test_input next next validate back
 *
 * Each word is an intent (prev, next, validate, back, menu). The board's own topology
 * says which key or axis produces it, so the same words work on a keyboard board and on
 * a rotary board (a keyboard board gets the arrows, Enter and Esc libinput maps); the event goes through INPUT_INJECT_EVENT, the way kb_iomatrix and
 * btn_gpio feed the ring.
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/input_ioctl.h>

#define GAP_MS 150

static const struct {
    const char *word;
    uint8_t     intent;
} k_words[] = {
    { "prev", INPUT_INTENT_PREV }, { "next", INPUT_INTENT_NEXT },
    { "validate", INPUT_INTENT_VALIDATE }, { "back", INPUT_INTENT_BACK },
    { "menu", INPUT_INTENT_MENU },
};

static void pause_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static int inject(int fd, uint8_t type, uint16_t code, int32_t value)
{
    input_event_t ev = { .time_ms = 0, .type = type, .code = code, .value = value };
    return ioctl(fd, INPUT_INJECT_EVENT, &ev);
}

static const struct {
    uint8_t  intent;
    uint16_t code;
} k_keyboard[] = {
    { INPUT_INTENT_PREV, KEY_UP },        { INPUT_INTENT_NEXT, KEY_DOWN },
    { INPUT_INTENT_VALIDATE, KEY_ENTER }, { INPUT_INTENT_BACK, KEY_ESC },
};

static int press_key(int fd, uint16_t code)
{
    if (inject(fd, INPUT_EV_KEY, code, INPUT_VAL_PRESS) != 0) return -1;
    pause_ms(40);
    return inject(fd, INPUT_EV_KEY, code, INPUT_VAL_RELEASE);
}

static int press(int fd, const input_topology_t *topo, uint8_t intent)
{
    if (topo->flags & INPUT_TOPO_KEYBOARD) {
        for (unsigned i = 0; i < sizeof(k_keyboard) / sizeof(k_keyboard[0]); i++)
            if (k_keyboard[i].intent == intent) return press_key(fd, k_keyboard[i].code);
        return -1;
    }
    for (int i = 0; i < topo->n_keys; i++) {
        if (topo->keys[i].intent != intent) continue;
        return press_key(fd, topo->keys[i].code);
    }
    for (int i = 0; i < topo->n_axes; i++) {
        const input_axis_map_t *ax = &topo->axes[i];
        int step = ax->counts_per_step ? ax->counts_per_step : 1;
        if (ax->intent_pos == intent) return inject(fd, INPUT_EV_REL, ax->code, step);
        if (ax->intent_neg == intent) return inject(fd, INPUT_EV_REL, ax->code, -step);
    }
    return -1;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16], *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 16);
    (void)cwd;
    if (argc < 2) {
        duneos_bin_err("test_input", "usage: test_input prev|next|validate|back|menu ...");
        duneos_exit(1);
    }

    int fd = open("/dev/input/event0", O_RDWR);
    input_topology_t topo;
    if (fd < 0 || ioctl(fd, INPUT_GET_TOPOLOGY, &topo) != 0) {
        duneos_bin_err("test_input", "no input device");
        duneos_exit(2);
    }

    for (int a = 1; a < argc; a++) {
        int found = -1;
        for (unsigned w = 0; w < sizeof(k_words) / sizeof(k_words[0]); w++)
            if (strcmp(argv[a], k_words[w].word) == 0) found = (int)w;
        if (found < 0 || press(fd, &topo, k_words[found].intent) != 0) {
            duneos_bin_err("test_input", "cannot press that");
            close(fd);
            duneos_exit(3);
        }
        pause_ms(GAP_MS);
    }
    close(fd);
}
