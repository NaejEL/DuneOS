#pragma once

/*
 * settings_model — the pure half of the Settings app: board.info lookup, which
 * panels a capability snapshot shows, and the text formatting. No fd, no gfx,
 * no libdune, so tests/host compiles it with the host CC (test_settings_model).
 */

#include <stdbool.h>
#include <stdint.h>

/* Must equal `version:` in duneos.yaml — test_settings_model reads the manifest
 * and fails when they part, since an app has no handle on its own manifest. */
#define SM_APP_VERSION  "0.2.0"

enum {
    SM_ABOUT = 0,
    SM_MEMORY,
    SM_DISPLAY,
    SM_STORAGE,
    SM_SDCARD,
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
    bool sdctl;         /* /dev/sdctl exists              */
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

/* "<Action> failed: <err_text>", plus " (N files open)" on EBUSY when N > 0.
 * `err_text` is strerror(err), passed in so the model stays libc-agnostic. */
void sm_sd_fail_msg(const char *action, int err, const char *err_text,
                    uint32_t open_handles, char *out, int cap);

/* The format confirmation's title: "29.7 GiB: erases everything". */
void sm_sd_format_title(uint64_t card_bytes, char *out, int cap);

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
