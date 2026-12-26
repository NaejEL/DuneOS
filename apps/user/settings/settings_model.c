#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/backlight.h"
#include "duneos/sd_ioctl.h"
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

sm_fact_t sm_fact_get(const char *text, const char *key)
{
    char v[8];
    if (sm_info_get(text, key, v, sizeof(v)) < 0) return SM_FACT_ABSENT;
    if (strcmp(v, "true") == 0)  return SM_FACT_TRUE;
    if (strcmp(v, "false") == 0) return SM_FACT_FALSE;
    return SM_FACT_ABSENT;
}

void sm_caps_facts(const char *text, sm_caps_t *caps)
{
    caps->battery_fact = sm_fact_get(text, "battery");
    caps->sd_fact      = sm_fact_get(text, "sd_slot");
    caps->wifi_fact    = sm_fact_get(text, "wifi");
}

void sm_fmt_psram(const char *text, char *out, int cap)
{
    char v[12];
    if (sm_info_get(text, "psram", v, sizeof(v)) <= 0)
        snprintf(out, (size_t)cap, "unknown");
    else if (strcmp(v, "0") == 0)
        snprintf(out, (size_t)cap, "none");
    else
        snprintf(out, (size_t)cap, "%s MiB", v);
}

const char *sm_fact_word(sm_fact_t f)
{
    return f == SM_FACT_TRUE ? "yes" : f == SM_FACT_FALSE ? "no" : "unknown";
}

bool sm_battery_service_off(const sm_caps_t *caps)
{
    return !caps->battery && caps->battery_fact == SM_FACT_TRUE;
}

bool sm_panel_visible(int panel, const sm_caps_t *caps)
{
    if (panel < 0 || panel >= SM_PANEL_COUNT) return false;
    if (panel == SM_BRIGHTNESS) return caps->backlight_dimmable;
    if (panel == SM_SDCARD) return caps->sdctl;
    if (panel == SM_SLEEP) return caps->can_sleep;
    if (panel == SM_LEDRING) return caps->led_ring;
    if (panel == SM_WALLPAPER) return caps->sd_available;
    if (panel == SM_BATTERY)
        return caps->battery || caps->battery_fact == SM_FACT_TRUE;
    if (panel == SM_NETWORK) {
        if (caps->wifi_state) return true;
        if (caps->wifi_fact == SM_FACT_FALSE) return false;
        return caps->wifi_fact == SM_FACT_TRUE || caps->wifi_app;
    }
    return true;
}

int sm_visible_panels(const sm_caps_t *caps, int *out)
{
    int n = 0;
    for (int p = 0; p < SM_PANEL_COUNT; p++)
        if (sm_panel_visible(p, caps)) out[n++] = p;
    return n;
}

sm_sd_state_t sm_sd_state(const sm_caps_t *caps)
{
    if (caps->sd_available) return SM_SD_MOUNTED;
    return caps->sd_fact == SM_FACT_TRUE ? SM_SD_NO_CARD : SM_SD_HIDDEN;
}

bool sm_mount_visible(const char *mount, const sm_caps_t *caps)
{
    if (strcmp(mount, "/sd") == 0) return sm_sd_state(caps) != SM_SD_HIDDEN;
    return true;
}

const char *sm_panel_title(int panel)
{
    switch (panel) {
    case SM_ABOUT:   return "About";
    case SM_MEMORY:  return "Memory";
    case SM_DISPLAY: return "Display";
    case SM_THEME:   return "Theme";
    case SM_WALLPAPER: return "Wallpaper";
    case SM_BRIGHTNESS: return "Brightness";
    case SM_STORAGE: return "Storage";
    case SM_SDCARD:  return "SD card";
    case SM_BATTERY: return "Battery";
    case SM_NETWORK: return "Network";
    case SM_INPUT:   return "Input";
    case SM_LEDRING: return "LED ring";
    case SM_TIME:    return "Time";
    case SM_SLEEP:   return "Sleep";
    case SM_RESTART: return "Restart";
    default:         return "?";
    }
}

int sm_theme_index(const char *name)
{
    ui_theme_def_t def;
    for (int i = 0; name && ui_theme_def_at(i, &def) == 0; i++)
        if (strcmp(def.name, name) == 0) return i;
    return -1;
}

void sm_theme_row(int index, const char *active, char *out, int cap)
{
    ui_theme_def_t def;
    int found = ui_theme_def_at(index, &def) == 0;
    int on = found && active && strcmp(def.name, active) == 0;
    snprintf(out, (size_t)cap, "%c %s", on ? '*' : ' ', found ? def.name : "");
}

/* strcasecmp is not in the kernel export table. */
static int cmp_nocase(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb || !ca) return ca - cb;
    }
}

int sm_wall_init(char rows[][SM_WALL_NAME_MAX])
{
    snprintf(rows[0], SM_WALL_NAME_MAX, "None");
    return 1;
}

int sm_wall_add(char rows[][SM_WALL_NAME_MAX], int n, const char *entry)
{
    size_t len = entry ? strlen(entry) : 0;
    if (len < 4 || len >= SM_WALL_NAME_MAX || strchr(entry, '/') || strstr(entry, ".."))
        return n;
    if (cmp_nocase(entry + len - 3, ".dr") != 0) return n;

    int at = 1;
    while (at < n && cmp_nocase(rows[at], entry) <= 0) at++;
    if (at >= SM_WALL_MAX) return n;
    if (n < SM_WALL_MAX) n++;
    for (int i = n - 1; i > at; i--) memcpy(rows[i], rows[i - 1], SM_WALL_NAME_MAX);
    memcpy(rows[at], entry, len + 1);
    return n;
}

int sm_wall_build(char rows[][SM_WALL_NAME_MAX], const char *const *entries, int count)
{
    int n = sm_wall_init(rows);
    for (int i = 0; i < count; i++) n = sm_wall_add(rows, n, entries[i]);
    return n;
}

void sm_wall_row(char rows[][SM_WALL_NAME_MAX], int index, const char *active,
                 char *out, int cap)
{
    int on = index == 0 ? (!active || !active[0])
                        : (active && strcmp(rows[index], active) == 0);
    snprintf(out, (size_t)cap, "%c %s", on ? '*' : ' ', rows[index]);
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

static const char k_hold_ms[][5] = { "", "400", "600", "800", "1000", "1500" };
static const char k_wheel[][2]   = { "", "1" };

const char *sm_in_key(int group)
{
    return group == SM_IN_WHEEL ? "input.encoder_invert" : "input.long_ms";
}

int sm_in_count(int group)
{
    return group == SM_IN_WHEEL ? (int)(sizeof(k_wheel) / sizeof(k_wheel[0]))
                                : (int)(sizeof(k_hold_ms) / sizeof(k_hold_ms[0]));
}

const char *sm_in_value(int group, int choice)
{
    if (choice < 0 || choice >= sm_in_count(group)) return "";
    return group == SM_IN_WHEEL ? k_wheel[choice] : k_hold_ms[choice];
}

int sm_in_index(int group, const char *stored)
{
    if (!stored || !stored[0]) return 0;
    for (int i = 1; i < sm_in_count(group); i++)
        if (strcmp(sm_in_value(group, i), stored) == 0) return i;
    return 0;
}

void sm_in_row(int group, int choice, int selected, unsigned board_ms,
               char *out, int cap)
{
    char mark = choice == selected ? '*' : ' ';
    if (group == SM_IN_WHEEL)
        snprintf(out, (size_t)cap, "%c wheel: %s", mark,
                 choice == 0 ? "board" : "inverted");
    else if (choice == 0)
        snprintf(out, (size_t)cap, "%c hold: board %u ms", mark, board_ms);
    else
        snprintf(out, (size_t)cap, "%c hold: %s ms", mark, sm_in_value(group, choice));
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

int sm_sd_actions(int state, int *out)
{
    if (state == SDCTL_STATE_MOUNTED) {
        out[0] = SM_SD_EJECT;
        out[1] = SM_SD_FORMAT;
        return 2;
    }
    out[0] = SM_SD_REMOUNT;
    if (state == SDCTL_STATE_UNMOUNTABLE) {
        out[1] = SM_SD_FORMAT;
        return 2;
    }
    return 1;
}

const char *sm_sd_action_label(int action)
{
    switch (action) {
    case SM_SD_EJECT:  return "Eject";
    case SM_SD_FORMAT: return "Format...";
    case SM_SD_REMOUNT: return "Remount";
    default:           return "?";
    }
}

const char *sm_sd_state_text(int state)
{
    switch (state) {
    case SDCTL_STATE_MOUNTED: return "mounted";
    case SDCTL_STATE_EJECTED: return "ejected";
    case SDCTL_STATE_UNMOUNTABLE: return "unmountable";
    default:                  return "no card";
    }
}

const char *sm_sd_usb_text(uint8_t usb)
{
    if (usb & SDCTL_USB_MSC_OWNS)    return "host owns";
    if (usb & SDCTL_USB_MTP_SESSION) return "MTP session";
    return "idle";
}

const char *sm_fat_text(int fat_type)
{
    switch (fat_type) {
    case 12: return "FAT12";
    case 16: return "FAT16";
    case 32: return "FAT32";
    default: return "?";
    }
}

void sm_sd_fail_msg(const char *action, int err, const char *err_text,
                    uint32_t open_handles, char *out, int cap)
{
    if (err == EBUSY && open_handles > 0)
        snprintf(out, (size_t)cap, "%s failed: %s (%u files open)", action,
                 err_text, (unsigned)open_handles);
    else
        snprintf(out, (size_t)cap, "%s failed: %s", action, err_text);
}

void sm_sleep_fail_msg(int err, bool forced, uint32_t cpu_locks, const char *err_text,
                       char *out, int cap)
{
    if (err == EBUSY && !forced && cpu_locks > 0)
        snprintf(out, (size_t)cap, "Busy: audio or a USB transfer");
    else if (err == EBUSY)
        snprintf(out, (size_t)cap, "Busy: wake key held");
    else if (err == EAGAIN)
        snprintf(out, (size_t)cap, "Busy: SD card in use");
    else if (err == ENOTSUP)
        snprintf(out, (size_t)cap, "No wake key on this board");
    else if (err == EACCES)
        snprintf(out, (size_t)cap, "Sleep not permitted");
    else
        snprintf(out, (size_t)cap, "Sleep failed: %s", err_text);
}

bool sm_sleep_can_force(int err, bool forced, uint32_t cpu_locks)
{
    if (forced)
        return false;
    return (err == EBUSY && cpu_locks > 0) || err == EAGAIN;
}

void sm_sd_format_title(uint64_t card_bytes, char *out, int cap)
{
    char size[24];
    if (card_bytes == 0) {
        snprintf(out, (size_t)cap, "Erases everything");
        return;
    }
    sm_fmt_bytes(card_bytes, size, (int)sizeof(size));
    snprintf(out, (size_t)cap, "%s: erases everything", size);
}

static const uint8_t k_lr_levels[] = { 16, 32, 64, 96, 128, 192, 255 };

int sm_lr_rows(const led_ring_cfg_t *cfg, int *out)
{
    int n = 0;
    out[n++] = SM_LR_ON;
    out[n++] = SM_LR_MODE;
    out[n++] = SM_LR_PALETTE;
    out[n++] = SM_LR_LEVEL;
    if (cfg->mode == LEDSTRIP_TRIG_AMBIENT) out[n++] = SM_LR_FX;
    return n;
}

void sm_lr_row(int row, const led_ring_cfg_t *cfg, char *out, int cap)
{
    switch (row) {
    case SM_LR_ON:      snprintf(out, (size_t)cap, "light: %s", cfg->enabled ? "on" : "off"); break;
    case SM_LR_MODE:    snprintf(out, (size_t)cap, "mode: %s", led_ring_mode_name(cfg->mode)); break;
    case SM_LR_PALETTE: snprintf(out, (size_t)cap, "palette: %s", led_ring_palette_name(cfg->palette)); break;
    case SM_LR_LEVEL:   snprintf(out, (size_t)cap, "level: %u%%", (unsigned)cfg->level * 100u / 255u); break;
    case SM_LR_FX:      snprintf(out, (size_t)cap, "effect: %s", led_ring_fx_name(cfg->fx)); break;
    default:            snprintf(out, (size_t)cap, "?"); break;
    }
}

void sm_lr_step(int row, led_ring_cfg_t *cfg)
{
    switch (row) {
    case SM_LR_ON:
        cfg->enabled = !cfg->enabled;
        break;
    case SM_LR_MODE:
        cfg->mode = cfg->mode >= LEDSTRIP_TRIG_AMBIENT ? LEDSTRIP_TRIG_COMET : (uint8_t)(cfg->mode + 1);
        break;
    case SM_LR_PALETTE:
        do {
            cfg->palette = (uint8_t)((cfg->palette + 1) % LED_RING_PAL_COUNT);
        } while (cfg->palette == LED_RING_PAL_CUSTOM && cfg->nstops < 2);
        break;
    case SM_LR_LEVEL: {
        size_t n = sizeof(k_lr_levels) / sizeof(k_lr_levels[0]);
        size_t i = 0;
        while (i < n && k_lr_levels[i] <= cfg->level) i++;
        cfg->level = k_lr_levels[i < n ? i : 0];
        break;
    }
    case SM_LR_FX: {
        size_t n = led_ring_fx_count();
        size_t i = 0;
        while (i < n && led_ring_fx_at(i) != cfg->fx) i++;
        cfg->fx = led_ring_fx_at((i + 1) % n);
        break;
    }
    default:
        break;
    }
}

const char *sm_lr_pref(int row, const led_ring_cfg_t *cfg, char *val, int cap)
{
    switch (row) {
    case SM_LR_ON:
        snprintf(val, (size_t)cap, "%s", cfg->enabled ? "1" : "0");
        return LED_RING_PREF_ON;
    case SM_LR_MODE:
        snprintf(val, (size_t)cap, "%u", (unsigned)cfg->mode);
        return LED_RING_PREF_MODE;
    case SM_LR_PALETTE:
        snprintf(val, (size_t)cap, "%u", (unsigned)cfg->palette);
        return LED_RING_PREF_PALETTE;
    case SM_LR_LEVEL:
        snprintf(val, (size_t)cap, "%u", (unsigned)cfg->level);
        return LED_RING_PREF_LEVEL;
    case SM_LR_FX:
        snprintf(val, (size_t)cap, "%u", (unsigned)cfg->fx);
        return LED_RING_PREF_FX;
    default:
        val[0] = '\0';
        return LED_RING_PREF_ON;
    }
}

bool sm_ap_value(const char *text, const char *key, char *out, size_t cap)
{
    size_t klen = strlen(key);
    for (const char *line = text; line && *line; ) {
        if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
            const char *v = line + klen + 1;
            size_t n = 0;
            while (v[n] && v[n] != '\n' && v[n] != '\r') n++;
            if (n >= cap) n = cap - 1;
            memcpy(out, v, n);
            out[n] = '\0';
            return true;
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    out[0] = '\0';
    return false;
}

void sm_ap_parse(const char *state_text, bool installed, bool alive, sm_ap_view_t *v)
{
    memset(v, 0, sizeof(*v));
    v->installed = installed;
    if (!state_text || !alive) return;
    v->running = true;

    char tmp[32];
    sm_ap_value(state_text, "state", tmp, sizeof(tmp));
    v->enabled = strcmp(tmp, "ENABLED") == 0;
    sm_ap_value(state_text, "error", v->error, sizeof(v->error));
    if (strcmp(v->error, "none") == 0) v->error[0] = '\0';
    sm_ap_value(state_text, "detail", v->detail, sizeof(v->detail));
    if (!v->error[0]) v->detail[0] = '\0';
    sm_ap_value(state_text, "ssid", v->ssid, sizeof(v->ssid));
    sm_ap_value(state_text, "address", v->address, sizeof(v->address));
    if (sm_ap_value(state_text, "num_sta", tmp, sizeof(tmp))) v->stations = atoi(tmp);

    char wpa[8], km[24], pw[16];
    sm_ap_value(state_text, "wpa", wpa, sizeof(wpa));
    sm_ap_value(state_text, "key_mgmt", km, sizeof(km));
    sm_ap_value(state_text, "pairwise", pw, sizeof(pw));
    if (wpa[0] == '\0' || strcmp(wpa, "0") == 0 || km[0] == '\0' || strcmp(km, "none") == 0)
        snprintf(v->security, sizeof(v->security), "open");
    else
        snprintf(v->security, sizeof(v->security), "%s %s", km, pw);
}

void sm_ap_row(const sm_ap_view_t *v, char *out, int cap)
{
    if (!v->installed) {
        snprintf(out, (size_t)cap, "hostapd not installed");
    } else if (v->error[0]) {
        snprintf(out, (size_t)cap, "error: %s", v->detail[0] ? v->detail : v->error);
    } else if (v->running && v->enabled) {
        snprintf(out, (size_t)cap, "on: %s %s %d sta %s", v->ssid, v->address, v->stations,
                 v->security);
    } else {
        snprintf(out, (size_t)cap, "off");
    }
}

sm_ap_act_t sm_ap_toggle(const sm_ap_view_t *v)
{
    if (!v->running) return SM_AP_START;
    return v->enabled ? SM_AP_DISABLE : SM_AP_ENABLE;
}

bool sm_ap_has_name(const char *conf_data, const char *conf_etc)
{
    char ssid[SM_AP_SSID_MAX + 1];
    const char *const files[] = { conf_data, conf_etc };
    for (unsigned i = 0; i < 2; i++)
        if (files[i] && sm_ap_value(files[i], "ssid", ssid, sizeof(ssid)) &&
            sm_ap_check_ssid(ssid) == 0)
            return true;
    return false;
}

sm_ap_act_t sm_ap_toggle_named(const sm_ap_view_t *v, bool name_saved)
{
    sm_ap_act_t act = sm_ap_toggle(v);
    return (act == SM_AP_START && !name_saved) ? SM_AP_ASK_NAME : act;
}

bool sm_ap_start_status(const sm_ap_view_t *v, uint32_t elapsed_s, char *out, int cap)
{
    out[0] = '\0';
    if (v->running && v->enabled) return false;
    if (v->error[0]) return false;
    if (elapsed_s >= SM_AP_START_WAIT_S) {
        snprintf(out, (size_t)cap, "hostapd did not start the access point");
        return false;
    }
    snprintf(out, (size_t)cap, "Access point starting");
    return true;
}

int sm_ap_check_ssid(const char *ssid)
{
    size_t n = ssid ? strlen(ssid) : 0;
    if (n < 1 || n > SM_AP_SSID_MAX) return -EINVAL;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)ssid[i] < 0x20 || (unsigned char)ssid[i] == 0x7f) return -EINVAL;
    return 0;
}

int sm_ap_check_psk(const char *psk)
{
    size_t n = psk ? strlen(psk) : 0;
    if (n < SM_AP_PSK_MIN || n > SM_AP_PSK_MAX) return -EINVAL;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)psk[i] < 0x20 || (unsigned char)psk[i] > 0x7e) return -EINVAL;
    return 0;
}

void sm_apf_begin(sm_apf_t *f, sm_apf_step_t step, bool start_after_save)
{
    f->step             = step;
    f->start_after_save = start_after_save;
    f->ssid[0]          = '\0';
}

sm_apf_out_t sm_apf_submit(sm_apf_t *f, const char *text, const char *saved, char *ssid_out,
                           char *psk_out, size_t psk_cap)
{
    if (f->step == SM_APF_SSID) {
        if (sm_ap_check_ssid(text) != 0) return SM_APF_REJECT;
        snprintf(f->ssid, sizeof(f->ssid), "%s", text);
        if (sm_ap_check_psk(saved) != 0) {
            f->step = SM_APF_PSK;
            return SM_APF_NEXT;
        }
        snprintf(ssid_out, SM_AP_SSID_MAX + 1, "%s", f->ssid);
        snprintf(psk_out, psk_cap, "%s", saved);
        f->step = SM_APF_IDLE;
        return SM_APF_SAVE;
    }
    if (f->step != SM_APF_PSK || sm_ap_check_psk(text) != 0) return SM_APF_REJECT;
    const char *ssid = f->ssid[0] ? f->ssid : saved;
    f->step = SM_APF_IDLE;
    if (sm_ap_check_ssid(ssid) != 0) {
        f->start_after_save = false;
        f->ssid[0]          = '\0';
        return SM_APF_NO_NAME;
    }
    snprintf(ssid_out, SM_AP_SSID_MAX + 1, "%s", ssid);
    snprintf(psk_out, psk_cap, "%s", text);
    return SM_APF_SAVE;
}

void sm_apf_cancel(sm_apf_t *f)
{
    f->step             = SM_APF_IDLE;
    f->start_after_save = false;
    f->ssid[0]          = '\0';
}

bool sm_apf_saved(sm_apf_t *f, int rc)
{
    const bool start = rc == 0 && f->start_after_save;
    f->start_after_save = false;
    f->ssid[0]          = '\0';
    return start;
}

typedef struct {
    char *out;
    int   cap;
    int   len;
    bool  full;
} ap_out_t;

static void ap_put(ap_out_t *o, const char *s, size_t n)
{
    if (o->full || o->len + (int)n >= o->cap) {
        o->full = true;
        return;
    }
    memcpy(o->out + o->len, s, n);
    o->len += (int)n;
    o->out[o->len] = '\0';
}

static void ap_put_kv(ap_out_t *o, const char *key, const char *val)
{
    ap_put(o, key, strlen(key));
    ap_put(o, "=", 1);
    ap_put(o, val, strlen(val));
    ap_put(o, "\n", 1);
}

int sm_ap_conf_rewrite(const char *old, const char *ssid, const char *psk, char *out, int cap)
{
    if (sm_ap_check_ssid(ssid) != 0 || sm_ap_check_psk(psk) != 0) return -EINVAL;
    if (cap < 1) return -ENOSPC;
    out[0] = '\0';
    ap_out_t o = { out, cap, 0, false };

    static const char *const keys[] = { "ssid", "wpa", "wpa_key_mgmt", "rsn_pairwise",
                                        "wpa_passphrase" };
    const char *vals[] = { ssid, "2", "WPA-PSK", "CCMP", psk };
    bool done[5] = { false };

    if (!old) {
        ap_put_kv(&o, "interface", "ap0");
        ap_put_kv(&o, "hw_mode", "g");
        ap_put_kv(&o, "channel", "1");
    }
    for (const char *line = old; line && *line; ) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        int hit = -1;
        for (int k = 0; k < 5; k++) {
            size_t kl = strlen(keys[k]);
            if (len > kl && strncmp(line, keys[k], kl) == 0 && line[kl] == '=') hit = k;
        }
        if (hit < 0) {
            ap_put(&o, line, len);
            ap_put(&o, "\n", 1);
        } else if (!done[hit]) {
            ap_put_kv(&o, keys[hit], vals[hit]);
            done[hit] = true;
        }
        line = nl ? nl + 1 : NULL;
    }
    for (int k = 0; k < 5; k++)
        if (!done[k]) ap_put_kv(&o, keys[k], vals[k]);
    return o.full ? -ENOSPC : o.len;
}
