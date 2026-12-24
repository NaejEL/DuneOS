/*
 * recover — what the kernel puts on screen when the app that should be there cannot
 * be brought back (ADR 031 addendum). Text only: no wallpaper, no icons, no theme, so
 * it loads where nothing bigger does. A key stops the network daemons that init did not
 * start, then leaves; the supervisor opens the home app when this one exits.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/libdune.h"

#define STATE_PATH "/tmp/state/recover"
#define SLOTS_MAX  12

extern int duneos_supervisor_stop_by_name(const char *name);

static const char *const k_daemons[] = { "wifi_daemon", "hostapd", "dnsmasq" };

static void stop_loose_daemons(void)
{
    static duneos_slot_info_t slots[SLOTS_MAX];
    int n = duneos_supervisor_list_slots(slots, SLOTS_MAX);
    for (int i = 0; i < n; i++) {
        if (!slots[i].active || slots[i].restart_policy != DUNEOS_RESTART_NO) continue;
        for (unsigned d = 0; d < sizeof(k_daemons) / sizeof(k_daemons[0]); d++)
            if (strcmp(slots[i].name, k_daemons[d]) == 0)
                duneos_supervisor_stop_by_name(slots[i].name);
    }
}

static const struct { int code; const char *why; } k_reasons[] = {
    { ENOMEM, "not enough memory" },
    { ENOENT, "file not found" },
    { EACCES, "permission denied" },
    { ENOEXEC, "not a valid app" },
    { ENOTSUP, "not supported" },
    { EIO, "read error" },
};

static const char *reason_of(const char *err, char *buf, size_t cap)
{
    int code = atoi(err);
    for (unsigned i = 0; i < sizeof(k_reasons) / sizeof(k_reasons[0]); i++)
        if (k_reasons[i].code == code) return k_reasons[i].why;
    snprintf(buf, cap, "error %s", err[0] ? err : "?");
    return buf;
}

static void draw(gfx_ctx_t *g, const char *app, const char *err)
{
    const uint16_t bg = GFX_RGB(0, 0, 0), fg = GFX_RGB(255, 255, 255);
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    (void)w;
    gfx_fill(g, bg);
    char line[48];
    gfx_text(g, 4, 6, "Could not start", fg, bg);
    snprintf(line, sizeof(line), "%.40s", app[0] ? app : "the app");
    gfx_text(g, 4, 20, line, fg, bg);
    char fallback[24];
    gfx_text(g, 4, 34, reason_of(err, fallback, sizeof(fallback)), fg, bg);
    gfx_text(g, 4, h - 22, "Any key: stop Wi-Fi,", fg, bg);
    gfx_text(g, 4, h - 12, "then go home", fg, bg);
    gfx_flush(g);
}

static void state_value(const char *text, const char *key, char *out, size_t cap)
{
    size_t k = strlen(key);
    out[0] = '\0';
    for (const char *p = text; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        if (strncmp(p, key, k) != 0 || p[k] != '=') continue;
        size_t n = 0;
        while (p[k + 1 + n] && p[k + 1 + n] != '\n' && n + 1 < cap) {
            out[n] = p[k + 1 + n];
            n++;
        }
        out[n] = '\0';
        return;
    }
}

void app_main(void)
{
    char text[128] = "", app[64], err[16];
    int fd = open(STATE_PATH, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, text, sizeof(text) - 1);
        text[n > 0 ? n : 0] = '\0';
        close(fd);
    }
    state_value(text, "app", app, sizeof(app));
    state_value(text, "error", err, sizeof(err));

    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    duneos_input_t in;
    if (!g || duneos_input_open(&in) != 0) duneos_exit(10);
    draw(g, app, err);

    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(duneos_input_fd(&in), &rf);
        struct timeval tv = { 1, 0 };
        if (duneos_input_select(duneos_input_fd(&in) + 1, &rf, &tv) <= 0) continue;
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        if (duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX) > 0) break;
    }
    stop_loose_daemons();
    gfx_close(g);
    duneos_exit(0);
}
