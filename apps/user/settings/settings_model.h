#pragma once

/*
 * settings_model — the pure half of the Settings app: board.info lookup, which
 * panels a capability snapshot shows, and the text formatting. No fd, no gfx,
 * no libdune call of its own, so tests/host compiles it with the host CC
 * (test_settings_model); the theme names come from the pure ui_themes table.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/led_ring.h"

/* Must equal `version:` in duneos.yaml — test_settings_model reads the manifest
 * and fails when they part, since an app has no handle on its own manifest. */
#define SM_APP_VERSION  "0.6.0"

enum {
    SM_ABOUT = 0,
    SM_MEMORY,
    SM_DISPLAY,
    SM_THEME,
    SM_WALLPAPER,
    SM_BRIGHTNESS,
    SM_STORAGE,
    SM_SDCARD,
    SM_BATTERY,
    SM_NETWORK,
    SM_INPUT,
    SM_LEDRING,
    SM_TIME,
    SM_SLEEP,
    SM_RESTART,
    SM_PANEL_COUNT,
};

/* A board.info capability key (SETTINGS-03). Zero is "absent": a kernel older
 * than the key gets SETTINGS-01's behaviour. */
typedef enum { SM_FACT_ABSENT = 0, SM_FACT_FALSE, SM_FACT_TRUE } sm_fact_t;

/* What the running system shows at launch. The runtime sources say what runs
 * now; the facts say whether the board has the hardware at all (ADR 024). A
 * missing ambient file on a board that has the part is "service off", not
 * "no hardware". */
typedef struct {
    bool battery;       /* the power_supply attributes exist */
    bool sd_available;  /* duneos_vfs_sd_available()      */
    bool wifi_state;    /* /run/wifi exists         */
    bool wifi_app;      /* wifi.dap found in a scan dir   */
    bool backlight_dimmable;  /* the backlight attributes exist and max_brightness is above 1 */
    bool sdctl;         /* /dev/sdctl exists              */
    bool can_sleep;     /* /dev/power reports a wake pin  */
    bool led_ring;      /* _board.h declares a ring       */
    sm_fact_t battery_fact;   /* board.info battery:      */
    sm_fact_t sd_fact;        /* board.info sd_slot:      */
    sm_fact_t wifi_fact;      /* board.info wifi:         */
} sm_caps_t;

typedef enum { SM_SD_HIDDEN = 0, SM_SD_NO_CARD, SM_SD_MOUNTED } sm_sd_state_t;

/* Epochs before this are a clock counting from 1970 at boot, not a set clock.
 * Same threshold as the status bar's clock. */
#define SM_EPOCH_SET  1700000000LL

/* Copy the value of `key:` from board.info text into out. The key must start a
 * line and be followed by ':' — "display" does not match "display_bl:". A last
 * line with no newline still counts. Returns the value length, or -1. */
int sm_info_get(const char *text, const char *key, char *out, int cap);

/* `key: true` / `key: false` in board.info text; anything else is absent. */
sm_fact_t sm_fact_get(const char *text, const char *key);

/* Reads the three capability facts of board.info into caps. */
void sm_caps_facts(const char *text, sm_caps_t *caps);

/* "<n> MiB" or "none" from board.info's `psram:`, "unknown" when absent. */
void sm_fmt_psram(const char *text, char *out, int cap);

/* "yes" / "no" / "unknown". */
const char *sm_fact_word(sm_fact_t f);

/* The Battery and Network panels have no runtime source: the board has the
 * hardware and the service is not running. */
bool sm_battery_service_off(const sm_caps_t *caps);

bool sm_panel_visible(int panel, const sm_caps_t *caps);

/* Fills out[SM_PANEL_COUNT] with the visible panel ids, in menu order. */
int sm_visible_panels(const sm_caps_t *caps, int *out);

/* Storage row filter: /sd is hidden unless a card is mounted or the board has
 * a slot (sd_slot: true). */
bool sm_mount_visible(const char *mount, const sm_caps_t *caps);

sm_sd_state_t sm_sd_state(const sm_caps_t *caps);

const char *sm_panel_title(int panel);

/* SETTINGS-05: the SD card panel. `state` is SDCTL_STATE_*, `usb` the SDCTL_USB_*
 * flags of the info struct. */
enum { SM_SD_EJECT = 0, SM_SD_FORMAT, SM_SD_REMOUNT };

/* Fills out[2] with the action ids offered in `state`: Eject and Format when
 * mounted, Remount otherwise. Returns how many. */
int sm_sd_actions(int state, int *out);
const char *sm_sd_action_label(int action);
const char *sm_sd_state_text(int state);
const char *sm_sd_usb_text(uint8_t usb);

/* "FAT12", "FAT16", "FAT32", or "?" when the type is unknown. */
const char *sm_fat_text(int fat_type);

/* A refused deep sleep (ADR 067): the text for the confirmation's title, and whether
 * "Sleep anyway" is worth offering. `forced` is whether the refused request carried
 * PM_SUSPEND_FORCE; `cpu_locks` is the count PM_GET_STATUS reports after the refusal.
 * Forcing skips CPU locks and the SD unmount, not the wake key: EBUSY with CPU locks
 * held (unforced) and EAGAIN (the SD card cannot be unmounted) are the refusals it
 * overrides; EBUSY otherwise is the wake key, which it cannot. `err_text` is
 * strerror(err), passed in so the model stays libc-agnostic. */
void sm_sleep_fail_msg(int err, bool forced, uint32_t cpu_locks, const char *err_text,
                       char *out, int cap);
bool sm_sleep_can_force(int err, bool forced, uint32_t cpu_locks);

/* "<Action> failed: <err_text>", plus " (N files open)" on EBUSY when N > 0.
 * `err_text` is strerror(err), passed in so the model stays libc-agnostic. */
void sm_sd_fail_msg(const char *action, int err, const char *err_text,
                    uint32_t open_handles, char *out, int cap);

/* The format confirmation's title: "29.7 GiB: erases everything". */
void sm_sd_format_title(uint64_t card_bytes, char *out, int cap);
/* The Theme panel's rows: the system themes of /share/themes.bin, in file order. */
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
/* The Brightness panel (SETTINGS-04): a percentage in steps of
 * BACKLIGHT_PREF_STEP from BACKLIGHT_PREF_MIN to BACKLIGHT_PREF_MAX. */

/* The nearest step to a level read from the device, clamped into the range. */
uint32_t sm_brightness_snap(uint32_t pct);

/* The level `dir` (-1 / +1) steps from `cur`, clamped at both ends. */
uint32_t sm_brightness_step(uint32_t cur, int dir);

/* "60%  [######....]": the level and a bar of one cell per step. */
void sm_brightness_row(uint32_t pct, char *out, int cap);

/* "%u" of a level, the pref value duneos_pref_set("brightness") stores. */
void sm_brightness_value(uint32_t pct, char *out, int cap);

/* Status-bar text for the result of ui_theme_save(): "Saved", "Not saved: no
 * /data" for -ENODEV, "Not saved (<errno>)" otherwise. */
void sm_save_status(int rc, char *out, int cap);

/* The Input panel's two choice lists (SETTINGS-07). Row 0 of each is the board
 * default, stored as an empty value (ADR 054 has no unset): "" and any value the
 * list does not offer both select it. */
enum { SM_IN_WHEEL = 0, SM_IN_HOLD, SM_IN_GROUPS };

const char *sm_in_key(int group);                 /* the pref key */
int         sm_in_count(int group);
const char *sm_in_value(int group, int choice);   /* what to store, "" = board */
int         sm_in_index(int group, const char *stored);

/* "* wheel: inverted" / "  hold: 400 ms"; the hold board row names `board_ms`. */
void sm_in_row(int group, int choice, int selected, unsigned board_ms,
               char *out, int cap);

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

/* The LED ring panel (LED-RING-01): one row per setting, VALIDATE steps the row to its
 * next value. The ambient effect row is there only while the mode is ambient. */
enum { SM_LR_ON = 0, SM_LR_MODE, SM_LR_PALETTE, SM_LR_LEVEL, SM_LR_FX, SM_LR_ROWS };

/* Fills out[SM_LR_ROWS] with the visible row ids, in order; returns how many. */
int  sm_lr_rows(const led_ring_cfg_t *cfg, int *out);
/* "mode: comet" style row text. */
void sm_lr_row(int row, const led_ring_cfg_t *cfg, char *out, int cap);
/* The row's value moved on to its next one, wrapping. */
void sm_lr_step(int row, led_ring_cfg_t *cfg);
/* The pref the row stores in and the value to store. */
const char *sm_lr_pref(int row, const led_ring_cfg_t *cfg, char *val, int cap);

/* The Network panel's access-point row (hostapd, Linux names): what /run/hostapd says,
 * the SSID and passphrase checks, and the rewrite of /data/hostapd/hostapd.conf. */
#define SM_AP_STATE_PATH "/run/hostapd"
#define SM_AP_CONF_DIR   "/data/hostapd"
#define SM_AP_CONF_PATH  "/data/hostapd/hostapd.conf"
#define SM_AP_CONF_ETC_PATH "/etc/hostapd/hostapd.conf"
#define SM_AP_CONF_CAP   1024     /* bytes of hostapd.conf the app reads and writes */
#define SM_AP_SSID_MAX   32
#define SM_AP_PSK_MIN    8
#define SM_AP_PSK_MAX    63

typedef struct {
    bool installed;
    bool running;            /* a hostapd slot runs and its state file exists */
    bool enabled;            /* state=ENABLED */
    char error[16];          /* "" when none */
    char detail[48];         /* hostapd's own words for the error, "" when none */
    char ssid[SM_AP_SSID_MAX + 1];
    char address[16];
    char security[40];      /* "open", or the key management and cipher */
    int  stations;
} sm_ap_view_t;

/* The value of `key=` on a line of the text (a state file or hostapd.conf), into out, cut to
 * cap - 1 bytes. false, and out empty, when no line has it. */
bool sm_ap_value(const char *text, const char *key, char *out, size_t cap);

/* state_text is NULL when the state file does not exist; alive is whether a hostapd slot
 * runs (a killed daemon leaves its file behind). */
void sm_ap_parse(const char *state_text, bool installed, bool alive, sm_ap_view_t *v);

/* The row's value: "hostapd not installed", "off", "on: <ssid> <address> <n> sta <security>"
 * or "error: <name>". */
void sm_ap_row(const sm_ap_view_t *v, char *out, int cap);

typedef enum { SM_AP_START = 0, SM_AP_ENABLE, SM_AP_DISABLE, SM_AP_ASK_NAME } sm_ap_act_t;

/* What the on/off action does: start hostapd by name when it is not running, ENABLE when it
 * runs disabled, DISABLE when it runs enabled. */
sm_ap_act_t sm_ap_toggle(const sm_ap_view_t *v);

/* Whether either hostapd.conf (the saved one under /data, else the one under /etc) names the
 * access point; NULL for a file that does not exist. */
bool sm_ap_has_name(const char *conf_data, const char *conf_etc);

/* sm_ap_toggle, except that a start with no saved name asks for it first. */
sm_ap_act_t sm_ap_toggle_named(const sm_ap_view_t *v, bool name_saved);

/* The status line while the access point is being started: "Access point starting" until
 * it is ENABLED or an error shows (then ""), and past SM_AP_START_WAIT_S seconds the line
 * that says hostapd did not start it. Returns whether the start is still pending. */
#define SM_AP_START_WAIT_S 10
bool sm_ap_start_status(const sm_ap_view_t *v, uint32_t elapsed_s, char *out, int cap);

/* The name and passphrase entries of the access point, as one flow the host tests drive:
 * AP: turn on with no saved name asks for the name, then the passphrase (unless a valid
 * one is saved), then saves and starts. Cancelling an entry writes and starts nothing. */
typedef enum { SM_APF_IDLE = 0, SM_APF_SSID, SM_APF_PSK } sm_apf_step_t;

typedef struct {
    sm_apf_step_t step;
    bool          start_after_save;                 /* the flow was opened by AP: turn on */
    char          ssid[SM_AP_SSID_MAX + 1];         /* the name of a save waiting on the passphrase */
} sm_apf_t;

typedef enum {
    SM_APF_REJECT,   /* the entry is invalid: it stays open, nothing is written */
    SM_APF_NEXT,     /* the passphrase is asked next */
    SM_APF_SAVE,     /* write ssid and psk, then call sm_apf_saved() */
    SM_APF_NO_NAME,  /* a passphrase with no name to go with it: closed, nothing is written */
} sm_apf_out_t;

void sm_apf_begin(sm_apf_t *f, sm_apf_step_t step, bool start_after_save);

/* `text` is what the person submitted at f->step. `saved` is what the configuration holds
 * for the other half ("" when none): its passphrase at the name step, its name at the
 * passphrase step. On SM_APF_SAVE, ssid_out (SM_AP_SSID_MAX + 1) and psk_out (psk_cap) hold
 * what to write. */
sm_apf_out_t sm_apf_submit(sm_apf_t *f, const char *text, const char *saved, char *ssid_out,
                           char *psk_out, size_t psk_cap);

/* The entry was cancelled: back to idle, no start pending. */
void sm_apf_cancel(sm_apf_t *f);

/* The write ended with `rc`. True when the access point is to start now. */
bool sm_apf_saved(sm_apf_t *f, int rc);

/* 0, or -EINVAL: 1-32 printable bytes / 8-63 printable ASCII bytes. Checked before any write. */
int sm_ap_check_ssid(const char *ssid);
int sm_ap_check_psk(const char *psk);

/* Rewrites hostapd.conf text: ssid=, wpa=2, wpa_key_mgmt=WPA-PSK, rsn_pairwise=CCMP and
 * wpa_passphrase= are set (a repeated one is dropped), every other line is kept verbatim.
 * `old` NULL means no file: interface=ap0, hw_mode=g and channel=1 are written too.
 * Returns the length, -EINVAL for a bad SSID or passphrase, -ENOSPC when out is too small. */
int sm_ap_conf_rewrite(const char *old, const char *ssid, const char *psk, char *out, int cap);
