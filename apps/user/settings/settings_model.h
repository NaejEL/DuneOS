#pragma once

/*
 * settings_model — the pure half of the Settings app: board.info lookup, which
 * panels a capability snapshot shows, and the text formatting. No fd, no gfx,
 * no libdune call of its own, so tests/host compiles it with the host CC
 * (test_settings_model); the theme names come from the pure ui_themes table.
 */

#include <stdbool.h>
#include <stdint.h>

/* Must equal `version:` in duneos.yaml — test_settings_model reads the manifest
 * and fails when they part, since an app has no handle on its own manifest. */
#define SM_APP_VERSION  "0.1.0"

enum {
    SM_ABOUT = 0,
    SM_MEMORY,
    SM_DISPLAY,
    SM_THEME,
    SM_WALLPAPER,
    SM_STORAGE,
    SM_BATTERY,
    SM_NETWORK,
    SM_INPUT,
    SM_TIME,
    SM_RESTART,
    SM_PANEL_COUNT,
};

/* What the running system shows at launch. Runtime facts only (ADR 024): a
 * missing ambient file means the service is not running, not that the board
 * lacks the hardware — the UI hides the panel and claims nothing. */
typedef struct {
    bool battery;       /* /tmp/battery exists            */
    bool sd_available;  /* duneos_vfs_sd_available()      */
    bool wifi_state;    /* /tmp/state/wifi exists         */
    bool wifi_app;      /* wifi.dap found in a scan dir   */
} sm_caps_t;

/* Epochs before this are a clock counting from 1970 at boot, not a set clock.
 * Same threshold as the status bar's clock. */
#define SM_EPOCH_SET  1700000000LL

/* Copy the value of `key:` from board.info text into out. The key must start a
 * line and be followed by ':' — "display" does not match "display_bl:". A last
 * line with no newline still counts. Returns the value length, or -1. */
int sm_info_get(const char *text, const char *key, char *out, int cap);

bool sm_panel_visible(int panel, const sm_caps_t *caps);

/* Fills out[SM_PANEL_COUNT] with the visible panel ids, in menu order. */
int sm_visible_panels(const sm_caps_t *caps, int *out);

/* Storage row filter: /sd is hidden when no card is mounted. */
bool sm_mount_visible(const char *mount, const sm_caps_t *caps);

const char *sm_panel_title(int panel);

/* The Theme panel's rows: the system themes in ui_theme_def_at() order. */
int         sm_theme_count(void);
const char *sm_theme_name(int index);
int         sm_theme_index(const char *name);   /* -1 when it names none */

/* Row text: "* name" when `active` names row `index`, "  name" otherwise. */
void sm_theme_row(int index, const char *active, char *out, int cap);

/* The Wallpaper panel's rows (SETTINGS-08): row 0 is "None", then the `.dr` files
 * of the wallpaper directory, sorted without regard to case. At most SM_WALL_MAX
 * rows, "None" included: past that the alphabetically last names are left out. */
#define SM_WALL_MAX       10
#define SM_WALL_NAME_MAX  64    /* with the NUL: the pref value limit */

/* Row 0 only; returns the row count (1). */
int  sm_wall_init(char rows[][SM_WALL_NAME_MAX]);

/* Offers one directory entry: kept when it ends in ".dr" (any case), holds no
 * '/' and fits SM_WALL_NAME_MAX. Returns the new row count. */
int  sm_wall_add(char rows[][SM_WALL_NAME_MAX], int n, const char *entry);

/* sm_wall_init() then sm_wall_add() for each of `count` entries. */
int  sm_wall_build(char rows[][SM_WALL_NAME_MAX], const char *const *entries, int count);

/* "* name" when row `index` is the chosen one, "  name" otherwise. `active` is
 * the pref value: "" or NULL marks "None". */
void sm_wall_row(char rows[][SM_WALL_NAME_MAX], int index, const char *active,
                 char *out, int cap);

/* Status-bar text for the result of ui_theme_save(): "Saved", "Not saved: no
 * /data" for -ENODEV, "Not saved (<errno>)" otherwise. */
void sm_save_status(int rc, char *out, int cap);

/* "1023 B", "1.5 KiB", "3.0 MiB", "2.0 GiB" — one decimal, truncated. */
void sm_fmt_bytes(uint64_t bytes, char *out, int cap);

/* "59s", "1m 05s", "1h 00m", "2d 03h 04m". */
void sm_fmt_uptime(uint32_t secs, char *out, int cap);

bool sm_time_is_set(int64_t epoch);

/* "YYYY-MM-DD HH:MM" in UTC, or "not set". */
void sm_fmt_utc(int64_t epoch, char *out, int cap);

/* First visible row of a `visible`-row window over `count` rows that keeps
 * `sel` in view, moving the previous `top` as little as possible. */
int sm_window_top(int sel, int top, int count, int visible);
