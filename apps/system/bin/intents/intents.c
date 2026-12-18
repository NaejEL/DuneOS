#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <sys/select.h>

#include <duneos/input.h>
#include <duneos/libdune.h>

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outn(const char *s) { out(s); out("\r\n"); }

static const char *intent_name(uint8_t kind)
{
    switch (kind) {
    case INPUT_INTENT_PREV:     return "PREV";
    case INPUT_INTENT_NEXT:     return "NEXT";
    case INPUT_INTENT_ALT_PREV: return "ALT_PREV";
    case INPUT_INTENT_ALT_NEXT: return "ALT_NEXT";
    case INPUT_INTENT_VALIDATE: return "VALIDATE";
    case INPUT_INTENT_BACK:     return "BACK";
    case INPUT_INTENT_TEXT:     return "TEXT";
    case INPUT_INTENT_ERASE:    return "ERASE";
    case INPUT_INTENT_MENU:     return "MENU";
    default:                    return "?";
    }
}

static const char *phase_name(uint8_t phase)
{
    switch (phase) {
    case DUNEOS_POINTER_DOWN:   return "down";
    case DUNEOS_POINTER_MOVE:   return "move";
    case DUNEOS_POINTER_UP:     return "up";
    case DUNEOS_POINTER_CANCEL: return "cancel";
    default:                    return "?";
    }
}

/*
 * Prints what libinput makes of /dev/input/event0, one line each:
 *   INTENT <NAME>
 *   PTR    <down|move|up|cancel> <x> <y> <time_ms>
 * Ctrl-C ends it at the select below, where a shell stop request lands.
 */
void app_main(void)
{
    duneos_input_t in;
    if (duneos_input_open(&in) != 0) {
        outn("intents: /dev/input/event0 not available");
        return;
    }
    outn("[reading intents -- Ctrl-C to stop]");

    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(duneos_input_fd(&in), &rfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
        if (duneos_input_select(duneos_input_fd(&in) + 1, &rfds, &tv) <= 0)
            continue;

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        duneos_pointer_t pt;
        int np = 0;
        int n = duneos_input_read_ptr(&in, it, INPUT_INTENT_BATCH_MAX, &pt, 1, &np);
        if (n < 0) break;

        char line[64];
        if (np > 0) {
            snprintf(line, sizeof(line), "PTR    %s %d %d %u", phase_name(pt.phase),
                     (int)pt.x, (int)pt.y, (unsigned)pt.time_ms);
            outn(line);
        }
        for (int i = 0; i < n; i++) {
            snprintf(line, sizeof(line), "INTENT %s", intent_name(it[i].kind));
            outn(line);
        }
    }
    duneos_input_close(&in);
}
