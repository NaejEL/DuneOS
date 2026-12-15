#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/backlight.h"
#include "duneos/ui_themes.h"
#include "settings_model.h"

int sm_info_get(const char *text, const char *key, char *out, int cap)
{
    size_t klen = strlen(key);
    out[0] = '\0';
    for (const char *line = text; line; ) {
        if (strncmp(line, key, klen) == 0 && line[klen] == ':') {
            const char *v = line + klen + 1;
            while (*v == ' ') v++;
            int n = 0;
            for (; v[n] && v[n] != '\n' && v[n] != '\r' && n < cap - 1; n++)
                out[n] = v[n];
            out[n] = '\0';
            return n;
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    return -1;
}

bool sm_panel_visible(int panel, const sm_caps_t *caps)
{
    if (panel < 0 || panel >= SM_PANEL_COUNT) return false;
    if (panel == SM_BATTERY) return caps->battery;
    if (panel == SM_NETWORK) return caps->wifi_state || caps->wifi_app;
    if (panel == SM_BRIGHTNESS) return caps->backlight_dimmable;
    return true;
}

int sm_visible_panels(const sm_caps_t *caps, int *out)
{
    int n = 0;
    for (int p = 0; p < SM_PANEL_COUNT; p++)
        if (sm_panel_visible(p, caps)) out[n++] = p;
    return n;
}

bool sm_mount_visible(const char *mount, const sm_caps_t *caps)
{
    if (strcmp(mount, "/sd") == 0) return caps->sd_available;
    return true;
}

const char *sm_panel_title(int panel)
{
    switch (panel) {
    case SM_ABOUT:   return "About";
    case SM_MEMORY:  return "Memory";
    case SM_DISPLAY: return "Display";
    case SM_THEME:   return "Theme";
    case SM_BRIGHTNESS: return "Brightness";
    case SM_STORAGE: return "Storage";
    case SM_BATTERY: return "Battery";
    case SM_NETWORK: return "Network";
    case SM_INPUT:   return "Input";
    case SM_TIME:    return "Time";
    case SM_RESTART: return "Restart";
    default:         return "?";
    }
}

int sm_theme_count(void)
{
    return UI_THEME_COUNT;
}

const char *sm_theme_name(int index)
{
    const ui_theme_def_t *def = ui_theme_def_at(index);
    return def ? def->name : NULL;
}

int sm_theme_index(const char *name)
{
    for (int i = 0; i < UI_THEME_COUNT; i++)
        if (name && strcmp(ui_theme_def_at(i)->name, name) == 0) return i;
    return -1;
}

void sm_theme_row(int index, const char *active, char *out, int cap)
{
    const char *name = sm_theme_name(index);
    int on = name && active && strcmp(name, active) == 0;
    snprintf(out, (size_t)cap, "%c %s", on ? '*' : ' ', name ? name : "");
}

uint32_t sm_brightness_snap(uint32_t pct)
{
    if (pct <= BACKLIGHT_PREF_MIN) return BACKLIGHT_PREF_MIN;
    if (pct >= BACKLIGHT_PREF_MAX) return BACKLIGHT_PREF_MAX;
    return (pct + BACKLIGHT_PREF_STEP / 2) / BACKLIGHT_PREF_STEP * BACKLIGHT_PREF_STEP;
}

uint32_t sm_brightness_step(uint32_t cur, int dir)
{
    cur = sm_brightness_snap(cur);
    if (dir < 0) return cur > BACKLIGHT_PREF_MIN ? cur - BACKLIGHT_PREF_STEP : cur;
    if (dir > 0) return cur < BACKLIGHT_PREF_MAX ? cur + BACKLIGHT_PREF_STEP : cur;
    return cur;
}

void sm_brightness_row(uint32_t pct, char *out, int cap)
{
    char bar[BACKLIGHT_PREF_MAX / BACKLIGHT_PREF_STEP + 1];
    unsigned cells = sizeof(bar) - 1;
    unsigned lit = (unsigned)(pct / BACKLIGHT_PREF_STEP);
    if (lit > cells) lit = cells;
    for (unsigned i = 0; i < cells; i++) bar[i] = i < lit ? '#' : '.';
    bar[cells] = '\0';
    snprintf(out, (size_t)cap, "%u%%  [%s]", (unsigned)pct, bar);
}

void sm_brightness_value(uint32_t pct, char *out, int cap)
{
    snprintf(out, (size_t)cap, "%u", (unsigned)pct);
}

void sm_save_status(int rc, char *out, int cap)
{
    if (rc == 0)            snprintf(out, (size_t)cap, "Saved");
    else if (rc == -ENODEV) snprintf(out, (size_t)cap, "Not saved: no /data");
    else                    snprintf(out, (size_t)cap, "Not saved (%d)", -rc);
}

void sm_fmt_bytes(uint64_t bytes, char *out, int cap)
{
    static const char units[][4] = { "KiB", "MiB", "GiB" };
    if (bytes < 1024u) {
        snprintf(out, (size_t)cap, "%u B", (unsigned)bytes);
        return;
    }
    int u = 0;
    uint64_t div = 1024u;
    while (u < 2 && bytes >= div * 1024u) {
        div *= 1024u;
        u++;
    }
    uint64_t tenths = bytes * 10u / div;
    snprintf(out, (size_t)cap, "%llu.%u %s", (unsigned long long)(tenths / 10u),
             (unsigned)(tenths % 10u), units[u]);
}

void sm_fmt_uptime(uint32_t secs, char *out, int cap)
{
    unsigned d = secs / 86400u, h = secs % 86400u / 3600u;
    unsigned m = secs % 3600u / 60u, s = secs % 60u;
    if (d)      snprintf(out, (size_t)cap, "%ud %02uh %02um", d, h, m);
    else if (h) snprintf(out, (size_t)cap, "%uh %02um", h, m);
    else if (m) snprintf(out, (size_t)cap, "%um %02us", m, s);
    else        snprintf(out, (size_t)cap, "%us", s);
}

bool sm_time_is_set(int64_t epoch)
{
    return epoch >= SM_EPOCH_SET;
}

/* H. Hinnant's civil_from_days, in unsigned 32-bit arithmetic: a set clock is
 * past 2023, so the era is never negative, and an unsigned epoch lasts to 2106.
 * No gmtime in the export table to lean on. */
void sm_fmt_utc(int64_t epoch, char *out, int cap)
{
    if (!sm_time_is_set(epoch) || epoch > (int64_t)UINT32_MAX) {
        snprintf(out, (size_t)cap, "not set");
        return;
    }
    uint32_t e   = (uint32_t)epoch;
    uint32_t z   = e / 86400u + 719468u;
    uint32_t era = z / 146097u;
    uint32_t doe = z - era * 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp  = (5u * doy + 2u) / 153u;
    uint32_t d   = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t mo  = mp < 10u ? mp + 3u : mp - 9u;
    uint32_t y   = yoe + era * 400u + (mo <= 2u);
    uint32_t sod = e % 86400u;
    snprintf(out, (size_t)cap, "%04u-%02u-%02u %02u:%02u", (unsigned)y,
             (unsigned)mo, (unsigned)d, (unsigned)(sod / 3600u),
             (unsigned)(sod % 3600u / 60u));
}

int sm_window_top(int sel, int top, int count, int visible)
{
    if (visible <= 0 || count <= visible) return 0;
    if (sel < top) top = sel;
    if (sel >= top + visible) top = sel - visible + 1;
    if (top > count - visible) top = count - visible;
    return top < 0 ? 0 : top;
}
