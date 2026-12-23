/*
 * wifi_daemon — DuneOS WiFi control-plane daemon (wpa_supplicant spirit).
 *
 * Owns the STA link. Other apps never touch duneos_wifi_* directly; they
 * send plain-text commands to the "wifi_daemon" slot via duneos_send():
 *
 *   SCAN          scan, write /tmp/state/wifi_scan (seq-stamped blob)
 *   SURVEY [PASSIVE]  full scan (one row per BSSID, hidden SSIDs too), write
 *                 /tmp/state/wifi_survey; PASSIVE listens instead of probing
 *   JOIN <ssid>   connect to a network listed in known.yaml
 *   JOINTEMP <ssid>  connect to an open network for this session only: no key,
 *                 never saved, not retried after a disconnect or a lost link
 *   DISCONNECT    drop the link, no auto-reconnect until RECONNECT/JOIN
 *   RECONNECT     re-enable auto-connect to the best known network
 *   STATUS        refresh /tmp/state/wifi and /tmp/net_status immediately
 *
 * Known networks: /data/wifi/known.yaml, located by <duneos/known_yaml.h>
 * (reflash-proof; reads fall back to the board-provisioned
 * /etc/wifi/known.yaml seed when that file is absent or /data is not
 * mounted) —
 *   networks:
 *     - ssid: MyNet
 *       psk: secret123
 * Legacy /etc/wifi_daemon/config.yaml (ssid:/password:) is merged in
 * as one more known network to ease migration.
 *
 * Published state:
 *   /tmp/state/wifi       ambient_wifi_t (single write, ADR 027)
 *   /tmp/state/wifi_scan  { uint8 seq; uint8 count; duneos_wifi_ap_t[count] }
 *   /tmp/state/wifi_survey { uint8 seq; uint8 count; duneos_wifi_bss_t[count] }
 *   /tmp/net_status       text ip=/gw=/netmask=/ssid=/rssi= (for ifconfig)
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <net/if.h>
#include "duneos/eth_ioctl.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/libdune.h"
#include "duneos/wifi.h"
#include "duneos/dlog.h"
#include "duneos/known_yaml.h"
#include "duneos/sntp.h"
#include "wifi_policy.h"
#include "wifi_survey.h"

#define NET_STATUS     "/tmp/net_status"
#define WIFI_SCAN_PATH "/tmp/state/wifi_scan"
#define WIFI_SURVEY_PATH "/tmp/state/wifi_survey"

#define MAX_KNOWN       KNOWN_YAML_MAX_NETS
#define MAX_SCAN        16
#define RECV_TIMEOUT_S  5
#define MAX_BACKOFF_S   WP_MAX_BACKOFF_S
#define HK_WAKEUPS      6 /* 6 × 5 s recv timeouts ≈ 30 s housekeeping */

#define SNTP_SERVER     "pool.ntp.org"

/* The app toolchain's <sys/time.h> does not declare it; the kernel exports
 * it under DUNEOS_PERM_TIME and ignores tz. */
int settimeofday(const struct timeval *tv, const void *tz);

typedef struct {
    sntp_sched_t sntp;
    known_net_t known[MAX_KNOWN];
    int         nknown;
    wp_state_t  p;
    uint32_t    hk_wakeups;
} daemon_state_t;

static uint8_t s_scan_seq;
static uint8_t s_survey_seq;

/* ------------------------------------------------------------------ */
/* known.yaml parsing                                                  */
/* ------------------------------------------------------------------ */

static int find_known(const known_net_t *nets, int count, const char *ssid) {
  for (int i = 0; i < count; i++)
    if (strcmp(nets[i].ssid, ssid) == 0) return i;
  return -1;
}

static int load_known(known_net_t *nets) {
  char path[KNOWN_YAML_PATH_CAP];
  int rc = known_yaml_store_lookup(path, sizeof(path));
  int count = known_yaml_store_load(rc, path, nets, MAX_KNOWN);
  if (count < 0) count = 0;

  char legacy[64];
  if (duneos_config_path("wifi_daemon", legacy, sizeof(legacy)) == 0)
    known_yaml_merge_legacy(legacy, nets, &count, MAX_KNOWN);
  return count;
}

/* ------------------------------------------------------------------ */
/* Published state                                                     */
/* ------------------------------------------------------------------ */

/* Every published file goes through here. With WiFi up, free INTERNAL RAM sits
 * under tmpfs's chunk threshold, so a file's bytes can only land in the chunk it
 * already owns: each one is written once at start (publish_initial_state), and
 * O_TRUNC keeps that chunk (RAM-02). A failure here used to be silent, which is
 * how `iw dev wlan0 scan` timed out while the scan itself had succeeded. */
static bool publish_file(const char *path, const void *buf, size_t len) {
  mkdir(AMBIENT_STATE_DIR, 0755);
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    DLOGW("cannot open %s (errno %d)", path, errno);
    return false;
  }

  ssize_t w = 0;
  int werr = 0;
  if (len > 0) {
    w = write(fd, buf, len);
    werr = errno;
  }
  close(fd);
  if (w != (ssize_t)len) {
    DLOGW("short write to %s: %d of %u (errno %d)", path, (int)w,
          (unsigned)len, werr);
    return false;
  }
  return true;
}

static void publish_ambient(uint8_t state, int8_t rssi, const char *ssid) {
  ambient_wifi_t w = {.state = state, .rssi_dbm = rssi, .ssid = ""};
  if (ssid) snprintf(w.ssid, sizeof(w.ssid), "%s", ssid);
  publish_file(AMBIENT_WIFI_PATH, &w, sizeof(w));
}

static void write_net_status(const duneos_net_info_t *info) {
  char buf[256];
  int n =
      snprintf(buf, sizeof(buf), "ip=%s\ngw=%s\nnetmask=%s\nssid=%s\nrssi=%d\n",
               info->ip, info->gw, info->netmask, info->ssid, (int)info->rssi);
  if (n < 0) return;
  if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
  publish_file(NET_STATUS, buf, (size_t)n);
}

static uint8_t pub_ambient(wp_pub_t p) {
  return p == WP_PUB_DOWN ? AMBIENT_WIFI_DOWN : AMBIENT_WIFI_CONNECTING;
}

/* Whether the user left wlan0 up. IFF_UP is no guide: the kernel clears it each time it
 * releases the radio. Anything unreadable counts as up: the daemon must never stay off
 * the air because a status read failed. */
static bool iface_is_up(void *ctx) {
  (void)ctx;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return true;
  struct ifreq r;
  memset(&r, 0, sizeof(r));
  strncpy(r.ifr_name, "wlan0", IF_NAMESIZE - 1);
  bool up = true;
  if (ioctl(fd, SIOCGIFFLAGS, &r) == 0) up = wp_iface_up_from_flags(r.ifr_flags);
  close(fd);
  return up;
}

static void publish_up(const duneos_net_info_t *info) {
  write_net_status(info);
  publish_ambient(AMBIENT_WIFI_UP, info->rssi, info->ssid);
}

static void clear_net_status(void) {
  publish_file(NET_STATUS, NULL, 0);
}

/* The scan both callers want: results clamped to MAX_SCAN, a failure logged. */
static int scan_aps(duneos_wifi_ap_t *aps) {
  int n = duneos_wifi_scan(aps, MAX_SCAN);
  if (n < 0) DLOGW("scan failed (%d)", n);
  return n > MAX_SCAN ? MAX_SCAN : n;
}

static void do_scan_cmd(void) {
  duneos_wifi_ap_t aps[MAX_SCAN];
  int n = scan_aps(aps);
  if (n < 0) return;

  uint8_t blob[2 + MAX_SCAN * sizeof(duneos_wifi_ap_t)];
  blob[0] = ++s_scan_seq;
  blob[1] = (uint8_t)n;
  memcpy(blob + 2, aps, (size_t)n * sizeof(duneos_wifi_ap_t));

  if (publish_file(WIFI_SCAN_PATH, blob, 2 + (size_t)n * sizeof(duneos_wifi_ap_t)))
    DLOGI("scan done, %d AP(s)", n);
}

/* /tmp/state outlives a daemon restart, and readers only take a seq that
 * differs from the one they hold: restarting at 0 could re-issue the stale
 * file's seq and have the first fresh scan or survey ignored. */
static uint8_t seed_seq(const char *path) {
  uint8_t seq = 0;
  int fd = open(path, O_RDONLY);
  if (fd < 0) return seq;
  uint8_t b;
  if (read(fd, &b, 1) == 1) seq = b;
  close(fd);
  return seq;
}

/* One write per published file before the first duneos_wifi_* call, while free
 * INTERNAL RAM still clears tmpfs's threshold: each file now owns the chunk its
 * later rewrites reuse. net_status gets a bare newline (no ip= line) because an
 * empty file allocates no chunk. The survey gets its seq byte alone: wifiscan
 * would show a {seq, 0} blob as a finished survey with no AP ("No AP seen"),
 * while a 1-byte file is no survey to it, and still seeds the seq. */
static void publish_initial_state(void) {
  const uint8_t scan[2] = {s_scan_seq, 0};
  publish_file(WIFI_SCAN_PATH, scan, sizeof(scan));
  publish_file(WIFI_SURVEY_PATH, &s_survey_seq, 1);
  publish_file(NET_STATUS, "\n", 1);
}

static bool survey_publish(const uint8_t *blob, size_t len) {
  return publish_file(WIFI_SURVEY_PATH, blob, len);
}

static void do_survey_cmd(bool passive) {
  static const wifi_survey_ops_t ops = {malloc, free, duneos_wifi_survey,
                                        survey_publish};
  int n = wifi_survey_run(&ops, &s_survey_seq, passive);
  if (n == -ENOMEM)
    DLOGW("survey: no memory for the %u B buffer", (unsigned)wifi_survey_block_size());
  else if (n < 0)
    DLOGW("survey failed (%d)", n);
  else
    DLOGI("survey done, %d BSS(s)", n);
}

/* ------------------------------------------------------------------ */
/* Link management                                                     */
/* ------------------------------------------------------------------ */

/* 0 when connected, else the errno of the failed attempt. */
static int connect_to(const char *ssid, const char *psk) {
  publish_ambient(AMBIENT_WIFI_CONNECTING, 0, ssid);
  DLOGI("connecting to '%s'...", ssid);

  errno = 0;
  if (duneos_wifi_sta_connect(ssid, psk, 30000) != 0) {
    int err = errno > 0 ? errno : EIO;
    if (err == ENETDOWN)
      DLOGI("connect to '%s': the interface is down", ssid);
    else
      DLOGW("connect to '%s' failed", ssid);
    clear_net_status();
    return err;
  }

  duneos_net_info_t info;
  if (duneos_wifi_get_info(&info) == 0) {
    publish_up(&info);
    DLOGI("connected  ip=%s  rssi=%d dBm", info.ip,
         (int)info.rssi);
  } else {
    publish_ambient(AMBIENT_WIFI_UP, 0, ssid);
  }
  return 0;
}

static uint32_t mono_seconds(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)ts.tv_sec;
}

/* Blocks the daemon for at most the DNS lookup plus one SO_RCVTIMEO wait of
 * SNTP_TIMEOUT_MS inside sntp_query(); commands queue in the mailbox. */
static void sntp_maybe_sync(daemon_state_t *st) {
  uint32_t now = mono_seconds();
  if (!sntp_due(&st->sntp, st->p.connected, now)) return;

  sntp_time_t t;
  int rc = sntp_query(SNTP_SERVER, SNTP_TIMEOUT_MS, &t);
  if (rc == 0) {
    struct timeval tv = {.tv_sec = (time_t)t.unix_sec,
                         .tv_usec = (suseconds_t)t.usec};
    if (settimeofday(&tv, NULL) != 0) rc = -errno;
  }
  sntp_sched_note(&st->sntp, rc == 0, now);
  if (rc == 0)
    DLOGI("sntp %s: clock set to %lld", SNTP_SERVER, (long long)t.unix_sec);
  else
    DLOGW("sntp %s failed (errno %d)", SNTP_SERVER, -rc);
}

static void mark_connected(daemon_state_t *st, const char *temp_ssid) {
  wp_connected(&st->p, temp_ssid);
  st->hk_wakeups = 0;
  sntp_sched_reset(&st->sntp);
  sntp_maybe_sync(st);
}

/* Scan and return the known network with the best RSSI (scan results are
 * sorted RSSI-descending), or -1 if none in range. */
static int pick_best_known(const known_net_t *nets, int nknown, int *err) {
  duneos_wifi_ap_t aps[MAX_SCAN];
  int n = scan_aps(aps);
  if (n < 0) {
    *err = -n;
    return -1;
  }

  for (int i = 0; i < n; i++) {
    int k = find_known(nets, nknown, aps[i].ssid);
    if (k >= 0) return k;
  }
  return -1;
}

/* ssid may be NULL (no target yet — e.g. nothing known in range). Keeping
 * the failing target's ssid in the CONNECTING ambient lets the UI offer a
 * password re-prompt for exactly that network. */
static void schedule_retry(daemon_state_t *st, const char *ssid) {
  publish_ambient(AMBIENT_WIFI_CONNECTING, 0, ssid);
  st->p.retry_wakeups = (st->p.backoff_s + RECV_TIMEOUT_S - 1) / RECV_TIMEOUT_S;
  st->p.backoff_s *= 2;
  if (st->p.backoff_s > MAX_BACKOFF_S) st->p.backoff_s = MAX_BACKOFF_S;
}

static void on_link_lost(daemon_state_t *st) {
  DLOGW("link lost");
  wp_pub_t pub = wp_on_link_lost(&st->p, iface_is_up(NULL), st->nknown);
  duneos_wifi_sta_disconnect();
  clear_net_status();
  publish_ambient(pub_ambient(pub), 0, NULL);
}

static void auto_connect(daemon_state_t *st) {
  int err = 0;
  int k = pick_best_known(st->known, st->nknown, &err);
  if (k < 0 && err == ENETDOWN) {
    wp_connect_failed(&st->p, err, false);
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
    return;
  }
  if (k < 0) {
    /* Silent once the backoff reaches MAX_BACKOFF_S: a board with no card must not
     * write the flash every minute for as long as nothing is in range. */
    if (st->p.backoff_s < MAX_BACKOFF_S)
      DLOGW("no known network in range, retry in %lu s",
            (unsigned long)st->p.backoff_s);
    schedule_retry(st, NULL);
    return;
  }
  int rc = connect_to(st->known[k].ssid, st->known[k].psk);
  if (rc == 0) {
    mark_connected(st, NULL);
  } else if (wp_connect_failed(&st->p, rc, false) == WP_RETRY_BACKOFF) {
    schedule_retry(st, st->known[k].ssid);
  } else {
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  }
}

/* ------------------------------------------------------------------ */
/* Command handling                                                   */
/* ------------------------------------------------------------------ */

static void cmd_status(daemon_state_t *st) {
  if (st->p.connected) {
    duneos_net_info_t info;
    if (iface_is_up(NULL) && duneos_wifi_get_info(&info) == 0) {
      publish_up(&info);
      return;
    }
    on_link_lost(st);
    return;
  }
  clear_net_status();
  publish_ambient(pub_ambient(wp_status_idle(&st->p, iface_is_up(NULL), st->nknown)), 0, NULL);
}

static void cmd_join(daemon_state_t *st, const char *ssid) {
  while (*ssid == ' ') ssid++;
  if (!*ssid) {
    DLOGW("JOIN without ssid");
    return;
  }

  int k = find_known(st->known, st->nknown, ssid);
  if (k < 0) {
    /* The UI may have just rewritten known.yaml — pick up the new entry. */
    st->nknown = load_known(st->known);
    k = find_known(st->known, st->nknown, ssid);
  }
  if (k < 0) {
    DLOGW("JOIN '%s': not in known.yaml", ssid);
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
    return;
  }

  st->p.user_disconnected = false;
  if (st->p.connected) {
    duneos_wifi_sta_disconnect();
    st->p.connected = false;
    clear_net_status();
  }

  int rc = connect_to(st->known[k].ssid, st->known[k].psk);
  if (rc == 0) {
    mark_connected(st, NULL);
  } else if (wp_connect_failed(&st->p, rc, false) == WP_RETRY_BACKOFF) {
    st->p.backoff_s = 5;
    schedule_retry(st, st->known[k].ssid);
  } else {
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  }
}

/* A session-only join of an open network: no key, nothing written to the saved list,
 * and wp_link_lost()/wp_user_disconnect() forget it, so no retry ever targets it. */
static void cmd_join_temp(daemon_state_t *st, const char *ssid) {
  while (*ssid == ' ') ssid++;

  uint8_t blob[2 + MAX_SCAN * sizeof(duneos_wifi_ap_t)];
  int fd = open(WIFI_SCAN_PATH, O_RDONLY);
  ssize_t len = 0;
  if (fd >= 0) {
    len = read(fd, blob, sizeof(blob));
    close(fd);
  }
  int rc = wp_temp_join_check(blob, len > 0 ? (size_t)len : 0, ssid);
  if (rc == -EACCES) {
    DLOGW("JOINTEMP '%s': secured network, refused", ssid);
    return;
  }
  if (rc != 0) {
    DLOGW("JOINTEMP: bad ssid");
    return;
  }

  st->p.user_disconnected = false;
  if (st->p.connected) {
    duneos_wifi_sta_disconnect();
    st->p.connected = false;
    clear_net_status();
  }

  rc = connect_to(ssid, "");
  if (rc == 0) {
    mark_connected(st, ssid);
  } else {
    wp_connect_failed(&st->p, rc, true);
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  }
}

static void handle_cmd(daemon_state_t *st, char *cmd) {
  if (strcmp(cmd, "SCAN") == 0) {
    do_scan_cmd();
  } else if (strcmp(cmd, "SURVEY") == 0) {
    do_survey_cmd(false);
  } else if (strcmp(cmd, "SURVEY PASSIVE") == 0) {
    do_survey_cmd(true);
  } else if (strncmp(cmd, "JOINTEMP ", 9) == 0) {
    cmd_join_temp(st, cmd + 9);
  } else if (strncmp(cmd, "JOIN ", 5) == 0) {
    cmd_join(st, cmd + 5);
  } else if (strcmp(cmd, "DISCONNECT") == 0) {
    DLOGI("user disconnect");
    duneos_wifi_sta_disconnect();
    wp_user_disconnect(&st->p);
    clear_net_status();
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  } else if (strcmp(cmd, "RECONNECT") == 0) {
    DLOGI("reconnect enabled");
    st->p.user_disconnected = false;
    st->p.backoff_s = 5;
    st->p.retry_wakeups = 0;
  } else if (strcmp(cmd, "STATUS") == 0) {
    cmd_status(st);
  } else {
    DLOGW("unknown command '%s'", cmd);
  }
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

void app_main(void) {
  daemon_state_t st;
  memset(&st, 0, sizeof(st));
  wp_init(&st.p);

  dlog_open("wifi_daemon");

  s_scan_seq = seed_seq(WIFI_SCAN_PATH);
  s_survey_seq = seed_seq(WIFI_SURVEY_PATH);
  publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  publish_initial_state();

  st.nknown = load_known(st.known);
  DLOGI("%d known network(s)", st.nknown);

  /* No eager duneos_wifi_init() here: WiFi+lwIP grab ~40-50 KiB of internal
   * RAM, which starves the boot-time launch of the home app (g_shell 20 KiB
   * stack -> ESP_ERR_NO_MEM). scan/connect init the radio on first use, so
   * with no known networks and no commands the radio never comes up. */

  duneos_service_ready();

  for (;;) {
    duneos_msg_t msg;
    int n = duneos_recv(&msg, RECV_TIMEOUT_S * 1000);

    if (n > 0) {
      msg.data[sizeof(msg.data) - 1] = '\0';
      handle_cmd(&st, msg.data);
      continue;
    }

    if (st.p.connected) {
      if (++st.hk_wakeups < HK_WAKEUPS) continue;
      st.hk_wakeups = 0;
      duneos_net_info_t info;
      if (duneos_wifi_get_info(&info) == 0) {
        publish_up(&info);
        sntp_maybe_sync(&st);
      } else {
        on_link_lost(&st);
      }
      continue;
    }

    wp_action_t act = wp_timeout_step(&st.p, st.nknown, iface_is_up, NULL);
    if (act == WP_ACT_PUBLISH_DOWN)
      publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
    else if (act == WP_ACT_AUTO_CONNECT)
      auto_connect(&st);
  }
}
