/*
 * wpa_supplicant — the WiFi station daemon, wpa_supplicant's name, flags and config file
 * (ADR 083):
 *
 *   wpa_supplicant [-i wlan0] [-c FILE]
 *
 * -B is refused (WPA_NO_DETACH): the daemon starts with `wpa_supplicant &`. A second copy
 * refuses to run, so the control mailbox and the radio have one owner.
 *
 * The network list is /data/wpa_supplicant/wpa_supplicant.conf (or -c FILE), seeded from the
 * board's /etc/wpa_supplicant/wpa_supplicant.conf and, once, from the old known.yaml
 * (wpa_migrate.h). Other apps never touch duneos_wifi_* directly: they send control requests
 * (<duneos/wpa_client.h>, the verbs of wpa_cli) and read the answer from /run/wpa_reply.
 *
 * Published state, all written once at start so each file owns the tmpfs chunk its later
 * rewrites reuse (RAM-02):
 *   /run/wifi         ambient_wifi_t
 *   /run/net_status   text ip=/gw=/netmask=/ssid=/rssi= (for ifconfig)
 *   /run/wpa_reply    { uint8 seq; reply text }
 *   /run/wpa_req      a request too long for the mailbox, wiped once read
 *
 * The clock is not set here: ntpd does it. Where ntpd does not stay resident (no PSRAM) the
 * daemon runs `ntpd -q` after each link-up and hourly while connected.
 */

#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/dlog.h"
#include "duneos/eth_ioctl.h"
#include "duneos/libdune.h"
#include "duneos/logfmt.h"
#include "duneos/wifi.h"
#include "duneos/wpa_client.h"
#include "wifi_policy.h"
#include "wpa_ctrl.h"

#define ROUND_S         (WP_ROUND_MS / 1000)
#define MAX_BACKOFF_S   WP_MAX_BACKOFF_S
#define HK_WAKEUPS      6 /* 6 rounds of 5 s = 30 s housekeeping */
#define NTP_RETRY_MS    (30 * 1000)
#define NTP_RESYNC_MS   (3600 * 1000)
#define MIG_TRIES       3
#define REQ_CAP        (WPA_PSK_CAP + WPA_SSID_CAP + 48)

extern char **environ;

typedef struct {
  wpa_conf_t  conf;
  wp_state_t  p;
  char        path[64];
  uint32_t    hk_wakeups;
  int         cur_id;
  char        cur_ssid[WPA_SSID_CAP];
  pid_t       ntp_pid;
  uint32_t    ntp_next;  /* ms */
  log_repeat_t rep;
  uint8_t     reply_seq;
  uint8_t     mig_left;
} daemon_t;

static daemon_t D;

/* One fault streak for every cause: the first LOG_REPEAT_LIMIT failures after a success are
 * logged, the rest are not. */
static void warn(const char *what, int v) {
  if (log_repeat_failed(&D.rep)) DLOGW("%s (%d)", what, v);
}

/* ------------------------------------------------------------------ */
/* Published state                                                     */
/* ------------------------------------------------------------------ */

static void publish_file(const char *path, const void *buf, size_t len) {
  mkdir(AMBIENT_STATE_DIR, 0755);
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    DLOGW("cannot open %s (errno %d)", path, errno);
    return;
  }
  ssize_t w = 0;
  if (len > 0) w = write(fd, buf, len);
  close(fd);
  if (w != (ssize_t)len) {
    DLOGW("short write to %s (%d of %u)", path, (int)w, (unsigned)len);
  }
}

static void publish_ambient(uint8_t state, int8_t rssi, const char *ssid) {
  ambient_wifi_t w = {.state = state, .rssi_dbm = rssi, .ssid = ""};
  if (ssid) snprintf(w.ssid, sizeof(w.ssid), "%s", ssid);
  publish_file(AMBIENT_WIFI_PATH, &w, sizeof(w));
}

static void write_net_status(const duneos_net_info_t *info) {
  char buf[256];
  int n = snprintf(buf, sizeof(buf), "ip=%s\ngw=%s\nnetmask=%s\nssid=%s\nrssi=%d\n", info->ip,
                   info->gw, info->netmask, info->ssid, (int)info->rssi);
  if (n < 0) return;
  if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
  publish_file(AMBIENT_NET_STATUS_PATH, buf, (size_t)n);
}

static uint8_t pub_ambient(wp_pub_t p) {
  return p == WP_PUB_DOWN ? AMBIENT_WIFI_DOWN : AMBIENT_WIFI_CONNECTING;
}

/* Whether the user left wlan0 up. IFF_UP is no guide: the kernel clears it each time it
 * releases the radio. Anything unreadable counts as up: the daemon must never stay off the
 * air because a status read failed. */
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
  publish_file(AMBIENT_NET_STATUS_PATH, NULL, 0);
}

/* /run outlives a daemon restart and a client only takes a reply whose seq differs from the
 * one it saw: restarting at 0 could re-issue the stale file's seq. */
static void seed_reply_seq(void) {
  int fd = open(WPA_REPLY_PATH, O_RDONLY);
  if (fd < 0) return;
  uint8_t b;
  if (read(fd, &b, 1) == 1) D.reply_seq = b;
  close(fd);
}

static void wipe_file(const char *path, size_t n);

/* A SAVE_CONFIG that a stop cut short leaves the key list in /run: wipe it. */
static void publish_initial_state(void) {
  wipe_file(WPA_SAVE_PATH, sizeof(wpa_conf_t));
  unlink(WPA_SAVE_PATH);
  seed_reply_seq();
  publish_file(AMBIENT_NET_STATUS_PATH, "\n", 1);
  publish_file(WPA_REPLY_PATH, &D.reply_seq, 1);
  publish_file(WPA_REQ_PATH, "\n", 1);
}

/* ------------------------------------------------------------------ */
/* ntpd on the link                                                    */
/* ------------------------------------------------------------------ */

static uint32_t mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u;
}

static void ntp_step(void) {
  uint32_t now = mono_ms();
  if (D.ntp_pid > 0) {
    int st = 0;
    if (waitpid(D.ntp_pid, &st, WNOHANG) != D.ntp_pid) return;
    D.ntp_pid = 0;
    D.ntp_next = now + (st == 0 ? NTP_RESYNC_MS : NTP_RETRY_MS);
    return;
  }
  if ((int32_t)(now - D.ntp_next) < 0) return;
  D.ntp_next = now + NTP_RETRY_MS;
  if (duneos_app_running("ntpd")) return;

  char *argv[] = {(char *)"ntpd", (char *)"-q", NULL};
  pid_t pid;
  if (posix_spawnp(&pid, "ntpd", NULL, NULL, argv, environ) == 0)
    D.ntp_pid = pid;
  else
    warn("cannot start ntpd -q", errno);
}

/* ------------------------------------------------------------------ */
/* Link management                                                     */
/* ------------------------------------------------------------------ */

/* 0 when connected, else the errno of the failed attempt. */
static int connect_to(const char *ssid, const char *psk) {
  publish_ambient(AMBIENT_WIFI_CONNECTING, 0, ssid);

  errno = 0;
  if (duneos_wifi_sta_connect(ssid, psk, 30000) != 0) {
    int err = errno > 0 ? errno : EIO;
    if (err != ENETDOWN) warn("connect failed", err);
    clear_net_status();
    return err;
  }
  log_repeat_ok(&D.rep);

  duneos_net_info_t info;
  if (duneos_wifi_get_info(&info) == 0) publish_up(&info);
  else publish_ambient(AMBIENT_WIFI_UP, 0, ssid);
  return 0;
}

static void mark_connected(int id, const char *temp_ssid) {
  wp_connected(&D.p, temp_ssid);
  D.hk_wakeups = 0;
  D.cur_id = id;
  snprintf(D.cur_ssid, sizeof(D.cur_ssid), "%s", D.conf.net[id].ssid);
  D.ntp_next = mono_ms();
}

static void forget_link(int keep) {
  D.cur_id = -1;
  D.cur_ssid[0] = '\0';
  wpa_ctrl_forget_temp_but(&D.conf, keep);
}

static void schedule_retry(const char *ssid) {
  publish_ambient(AMBIENT_WIFI_CONNECTING, 0, ssid);
  D.p.retry_wakeups = (D.p.backoff_s + ROUND_S - 1) / ROUND_S;
  D.p.backoff_s *= 2;
  if (D.p.backoff_s > MAX_BACKOFF_S) D.p.backoff_s = MAX_BACKOFF_S;
}

static void on_link_lost(void) {
  warn("link lost", 0);
  wp_pub_t pub = wp_on_link_lost(&D.p, iface_is_up(NULL), wpa_ctrl_joinable(&D.conf));
  duneos_wifi_sta_disconnect();
  forget_link(-1);
  clear_net_status();
  publish_ambient(pub_ambient(pub), 0, NULL);
}

static void connect_net(int id, bool temp) {
  const wpa_net_t *n = &D.conf.net[id];
  int rc = connect_to(n->ssid, n->psk);
  if (rc == 0) {
    mark_connected(id, temp ? n->ssid : NULL);
  } else if (wp_connect_failed(&D.p, rc, temp) == WP_RETRY_BACKOFF) {
    D.p.backoff_s = 5;
    schedule_retry(n->ssid);
  } else {
    publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  }
}

static __attribute__((noinline)) void auto_connect(void) {
  duneos_wifi_ap_t aps[16];
  int n = duneos_wifi_scan(aps, 16);
  if (n < 0) {
    if (n == -ENETDOWN || errno == ENETDOWN) {
      wp_connect_failed(&D.p, ENETDOWN, false);
      publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
      return;
    }
    warn("scan failed", n);
    schedule_retry(NULL);
    return;
  }
  log_repeat_ok(&D.rep);
  if (n > 16) n = 16;

  const char *ssids[16];
  for (int i = 0; i < n; i++) ssids[i] = aps[i].ssid;
  int k = wpa_ctrl_pick(&D.conf, ssids, n);
  if (k < 0) {
    warn("no saved network in range", 0);
    schedule_retry(NULL);
    return;
  }
  log_repeat_ok(&D.rep);
  connect_net(k, false);
}

/* ------------------------------------------------------------------ */
/* The control interface                                               */
/* ------------------------------------------------------------------ */

static int op_scan(void *ctx) {
  (void)ctx;
  duneos_wifi_ap_t aps[16];
  int n = duneos_wifi_scan(aps, 16);
  if (n < 0) {
    warn("scan failed", n);
    return n;
  }
  log_repeat_ok(&D.rep);
  return 0;
}

static int op_survey(void *ctx, int passive, duneos_wifi_bss_t *rows, int max)
{
  (void)ctx;
  int n = duneos_wifi_survey(rows, max, passive);
  if (n < 0) {
    warn("survey failed", n);
    return n;
  }
  log_repeat_ok(&D.rep);
  return n > max ? max : n;
}

static void op_status(void *ctx, wpa_status_t *st) {
  (void)ctx;
  st->id = -1;
  if (D.p.connected) {
    duneos_net_info_t info;
    if (iface_is_up(NULL) && duneos_wifi_get_info(&info) == 0) {
      publish_up(&info);
      st->state = WPA_STATE_UP;
      st->id = D.cur_id;
      snprintf(st->ssid, sizeof(st->ssid), "%s", D.cur_ssid);
      snprintf(st->ip, sizeof(st->ip), "%s", info.ip);
      return;
    }
    on_link_lost();
  }
  clear_net_status();
  wp_pub_t pub = wp_status_idle(&D.p, iface_is_up(NULL), wpa_ctrl_joinable(&D.conf));
  publish_ambient(pub_ambient(pub), 0, NULL);
  st->state = pub == WP_PUB_DOWN ? WPA_STATE_DOWN : WPA_STATE_CONNECTING;
}

static int op_select(void *ctx, int id, int temp) {
  (void)ctx;
  D.p.user_disconnected = false;
  if (D.p.connected) {
    duneos_wifi_sta_disconnect();
    D.p.connected = false;
    clear_net_status();
    forget_link(id);
  }
  connect_net(id, temp != 0);
  return D.p.connected ? 0 : -EIO;
}

static void op_disconnect(void *ctx) {
  (void)ctx;
  duneos_wifi_sta_disconnect();
  wp_user_disconnect(&D.p);
  forget_link(-1);
  clear_net_status();
  publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
}

static void op_reconnect(void *ctx) {
  (void)ctx;
  D.p.user_disconnected = false;
  D.p.backoff_s = 5;
  D.p.retry_wakeups = 0;
}

/* Overwrites a file that held a key, in place. */
static void wipe_file(const char *path, size_t n) {
  char z[64];
  memset(z, 0, sizeof(z));
  int fd = open(path, O_RDWR);
  if (fd < 0) return;
  while (n) {
    size_t k = n < sizeof(z) ? n : sizeof(z);
    if (write(fd, z, k) < 0) {
      DLOGW("cannot wipe %s", path);
      break;
    }
    n -= k;
  }
  close(fd);
}

/* The writer is wpa_migrate -w, not part of this image: the list goes to it raw through
 * WPA_SAVE_PATH (it holds keys, and /run keeps no file modes), which is wiped and removed as
 * soon as the writer has exited. A writer that cannot start leaves the conf untouched and the
 * request answers FAIL. */
static int op_save(void *ctx, const wpa_conf_t *conf) {
  (void)ctx;
  int st = -1;
  publish_file(WPA_SAVE_PATH, conf, sizeof(*conf));
  char *argv[] = {(char *)"wpa_migrate", (char *)"-w", D.path, NULL};
  pid_t pid;
  if (posix_spawnp(&pid, "wpa_migrate", NULL, NULL, argv, environ) == 0) waitpid(pid, &st, 0);
  wipe_file(WPA_SAVE_PATH, sizeof(*conf));
  unlink(WPA_SAVE_PATH);
  if (st != 0) warn("cannot save the configuration", st);
  return st != 0 ? -EIO : 0;
}

static const wpa_ctrl_ops_t OPS = {NULL,         op_scan,       op_survey,    op_status,
                                   op_select,    op_disconnect, op_reconnect, op_save};

/* The reply is built on the heap for one request: 2.8 KB on the stack would be the daemon's
 * deepest frame for the sake of a rare verb. A reply may name a network, so it is wiped. */
static void answer(const char *line) {
  const size_t cap = 1 + WPA_REPLY_MAX + 1;
  uint8_t *blob = malloc(cap);
  if (!blob) {
    uint8_t fail[1 + 4] = {++D.reply_seq, 'F', 'A', 'I', 'L'};
    publish_file(WPA_REPLY_PATH, fail, sizeof(fail));
    return;
  }
  int n = wpa_ctrl_exec(&D.conf, &OPS, line, (char *)blob + 1, WPA_REPLY_MAX + 1);
  if (n < 0) n = 0;
  blob[0] = ++D.reply_seq;
  publish_file(WPA_REPLY_PATH, blob, 1 + (size_t)n);
  wpa_conf_wipe(blob, cap);
  free(blob);
}

/* A request too long for the mailbox waits in /run/wpa_req. The bytes are overwritten once
 * read: they may carry a key. */
static void handle_ctrl(void) {
  char req[REQ_CAP];
  int fd = open(WPA_REQ_PATH, O_RDONLY);
  if (fd < 0) return;
  ssize_t n = read(fd, req, sizeof(req) - 1);
  close(fd);
  if (n <= 0) return;
  wipe_file(WPA_REQ_PATH, (size_t)n);
  req[n] = '\0';
  answer(req);
  wpa_conf_wipe(req, sizeof(req));
}

static void handle_msg(char *cmd) {
  if (strcmp(cmd, WPA_CTRL_VERB) == 0) handle_ctrl();
  else answer(cmd);
  wpa_conf_wipe(cmd, strlen(cmd));
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

static int exists(const char *path) {
  int fd = open(path, O_RDONLY);
  if (fd >= 0) close(fd);
  return fd >= 0;
}

/* The files wpa_migrate reads; the data copy of known.yaml is in /data/wifi. */
static const char OLD_FILES[] =
    "/data/wifi/known.yaml\0/etc/wifi/known.yaml\0/etc/wifi_daemon/config.yaml";

/* With no data copy of the conf and an old file to take networks from, wpa_migrate writes
 * the conf once (in RAM when the data copy cannot be written); the daemon never reads the old
 * formats itself. Nonzero when it did not finish: the old files are untouched and it is tried
 * again, here and a few times later while the link is down. */
static int migrate_once(void) {
  if (exists(D.path)) return 0;
  const char *f = OLD_FILES;
  while (*f && !exists(f)) f += strlen(f) + 1;
  if (!*f) return 0;

  char *argv[] = {(char *)"wpa_migrate", (char *)"-c", D.path, NULL};
  pid_t pid;
  int st = -1;
  if (posix_spawnp(&pid, "wpa_migrate", NULL, NULL, argv, environ) == 0) waitpid(pid, &st, 0);
  return st != 0;
}

static int read_conf(void) {
  wpa_conf_err_t err;
  int rc = wpa_conf_load(wpa_conf_source(D.path, exists), &D.conf, &err);
  if (rc == -ENOENT) {
    D.conf.update_config = 1;
    return 0;
  }
  if (rc != 0) {
    char msg[64];
    wpa_conf_errmsg(&err, msg, sizeof(msg));
    DLOGE("%s", msg);
    duneos_bin_err("wpa_supplicant", msg);
  }
  return rc;
}

static int load_conf(const wpa_args_t *args) {
  if (args->conf[0]) {
    memcpy(D.path, args->conf, sizeof(args->conf));
  } else if (mkdir(WPA_DATA_DIR, 0755) == 0 || errno == EEXIST) {
    memcpy(D.path, WPA_DEFAULT_CONF, sizeof(WPA_DEFAULT_CONF));
  }
  D.mig_left = migrate_once() ? MIG_TRIES : 0;
  return read_conf();
}

/* Another running program of this name, looked for before this one writes anything. A
 * stopped record (active false) is not one; this program's own slot is one of the rows. */
static int other_instance_running(void) {
  int cap = duneos_supervisor_running_count() + 4;
  duneos_slot_info_t *slots = malloc((size_t)cap * sizeof(*slots));
  if (!slots) return -1;
  int n = duneos_supervisor_list_slots(slots, cap);
  int live = 0;
  for (int i = 0; i < n && i < cap; i++)
    if (slots[i].active && strcmp(slots[i].name, "wpa_supplicant") == 0) live++;
  free(slots);
  return live > 1;
}

/* Its own frame: the argument buffer would otherwise sit under the daemon's whole life. */
static __attribute__((noinline)) void read_args(wpa_args_t *args) {
  char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
  char *argv[8];
  int argc = duneos_bin_args_flags(ab, sizeof(ab), argv, 8);
  if (argc < 0) { argc = 2; argv[1] = (char *)"-"; }
  if (argc == 0) argc = 1;
  if (wpa_parse_args(argc, argv, args) != 0) {
    duneos_bin_err("wpa_supplicant", args->bad == 'B' ? WPA_NO_DETACH : WPA_USAGE);
    duneos_exit(WPA_EXIT_USAGE);
  }
}

/* The two halves of the loop, one caller each: inlined, or the Core has no room left for wpa_migrate. */
#define LOOP_PART static inline __attribute__((always_inline))

LOOP_PART bool serve(uint32_t wait_ms) {
  duneos_msg_t msg;
  if (duneos_recv(&msg, wait_ms) <= 0) return false;
  msg.data[sizeof(msg.data) - 1] = '\0';
  handle_msg(msg.data);
  return true;
}

LOOP_PART void timed_round(void) {
  if (D.p.connected) {
    ntp_step();
    if (++D.hk_wakeups < HK_WAKEUPS) return;
    D.hk_wakeups = 0;
    duneos_net_info_t info;
    if (duneos_wifi_get_info(&info) == 0) publish_up(&info);
    else on_link_lost();
    return;
  }

  if (D.mig_left && D.mig_left--) {
    if (migrate_once() == 0) {
      D.mig_left = 0;
      read_conf();
    }
  }

  wp_action_t act = wp_timeout_step(&D.p, wpa_ctrl_joinable(&D.conf), iface_is_up, NULL);
  if (act == WP_ACT_PUBLISH_DOWN) publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  else if (act == WP_ACT_AUTO_CONNECT) auto_connect();
}

void app_main(void) {
  wpa_args_t args;
  read_args(&args);
  int other = other_instance_running();
  if (other) {
    const char *why = other < 0 ? "out of memory" : "already running";
    duneos_bin_err("wpa_supplicant", why);
    DLOGE("%s", why);
    duneos_exit(1);
  }

  memset(&D, 0, sizeof(D));
  D.cur_id = -1;
  wp_init(&D.p);
  wpa_conf_init(&D.conf);


  publish_ambient(AMBIENT_WIFI_DOWN, 0, NULL);
  publish_initial_state();

  if (load_conf(&args) != 0) {
    duneos_exit(2);
    return;
  }

  /* No eager duneos_wifi_init(): WiFi + lwIP take ~40-50 KiB of internal RAM, which would
   * starve the boot-time launch of the home app. Scan and connect bring the radio up on first
   * use, so with no saved network and no request it never comes up. */

  duneos_service_ready();

  static const wp_loop_ops_t ops = {mono_ms, serve, timed_round};
  uint32_t last = mono_ms();
  for (;;) wp_loop_step(&last, &ops);
}
