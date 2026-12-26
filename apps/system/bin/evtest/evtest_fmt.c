#include "evtest_fmt.h"

#include <stdio.h>
#include <string.h>

static const char *key_name(uint16_t code, char *scratch, size_t n)
{
    switch (code) {
    case KEY_BACKSPACE: return "KEY_BACKSPACE";
    case KEY_TAB:       return "KEY_TAB";
    case KEY_ENTER:     return "KEY_ENTER";
    case KEY_ESC:       return "KEY_ESC";
    case KEY_DELETE:    return "KEY_DELETE";
    case KEY_CTRL:      return "KEY_CTRL";
    case KEY_SHIFT:     return "KEY_SHIFT";
    case KEY_ALT:       return "KEY_ALT";
    case KEY_OPT:       return "KEY_OPT";
    case KEY_FN:        return "KEY_FN";
    case KEY_UP:        return "KEY_UP";
    case KEY_DOWN:      return "KEY_DOWN";
    case KEY_LEFT:      return "KEY_LEFT";
    case KEY_RIGHT:     return "KEY_RIGHT";
    case ' ':           return "KEY_SPACE";
#ifdef DUNEOS_HAVE_TOUCH
    case BTN_TOUCH:     return "BTN_TOUCH";
#endif
    default:
        break;
    }
    if (code >= 'a' && code <= 'z') {
        snprintf(scratch, n, "KEY_%c", code - 'a' + 'A');
        return scratch;
    }
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) {
        snprintf(scratch, n, "KEY_%c", code);
        return scratch;
    }
    return "?";
}

int evtest_fmt_event(const input_event_t *ev, char *buf, size_t n)
{
    char scratch[8];
    const char *tname = ev->type == INPUT_EV_KEY ? "EV_KEY" : ev->type == INPUT_EV_REL ? "EV_REL" : "?";
    const char *cname = "?";
    if (ev->type == INPUT_EV_KEY) cname = key_name(ev->code, scratch, sizeof scratch);
    else if (ev->type == INPUT_EV_REL && ev->code == REL_WHEEL) cname = "REL_WHEEL";
#ifdef DUNEOS_HAVE_TOUCH
    if (ev->type == INPUT_EV_ABS) {
        tname = "EV_ABS";
        cname = ev->code == ABS_X ? "ABS_X" : ev->code == ABS_Y ? "ABS_Y" : "?";
    }
#endif

    int len = snprintf(buf, n, "Event: time %lu.%06lu, type %u (%s), code %u (%s), value %ld",
                       (unsigned long)(ev->time_ms / 1000),
                       (unsigned long)(ev->time_ms % 1000) * 1000ul,
                       (unsigned)ev->type, tname, (unsigned)ev->code, cname, (long)ev->value);
    return len < 0 || (size_t)len >= n ? -1 : len;
}

int evtest_fmt_header(unsigned idx, const char *device, const input_topology_t *topo,
                      char *buf, size_t n)
{
    int has_key = (topo->flags & INPUT_TOPO_KEYBOARD) || topo->n_keys > 0;
    int has_rel = topo->n_axes > 0;
    int len;

    switch (idx) {
    case 0: len = snprintf(buf, n, "Input driver version is 1.0.1"); break;
    case 1: len = snprintf(buf, n, "Input device name: \"%s\"", device); break;
    case 2: len = snprintf(buf, n, "Supported events:"); break;
    case 3:
#ifdef DUNEOS_HAVE_TOUCH
        if (topo->flags & INPUT_TOPO_TOUCH) {
            len = snprintf(buf, n, "  Event type 1 (EV_KEY)\n    Event code %d (BTN_TOUCH)", BTN_TOUCH);
            break;
        }
#endif
        if (!has_key) return 0;
        len = snprintf(buf, n, "  Event type 1 (EV_KEY)");
        break;
    case 4:
        if (!has_rel) return 0;
        len = snprintf(buf, n, "  Event type 2 (EV_REL)");
        break;
#ifdef DUNEOS_HAVE_TOUCH
    case 5:
        if (!(topo->flags & INPUT_TOPO_TOUCH)) return 0;
        len = snprintf(buf, n, "  Event type 3 (EV_ABS)\n    Event code 0 (ABS_X)\n    Event code 1 (ABS_Y)");
        break;
#endif
    case EVTEST_HEADER_LINES - 1: len = snprintf(buf, n, "Testing ... (interrupt to exit)"); break;
    default: return 0;
    }
    return len < 0 || (size_t)len >= n ? -1 : len;
}
