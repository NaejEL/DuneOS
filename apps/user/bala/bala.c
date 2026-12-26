/*
 * bala — a self-balancing app for the M5Stack Core on the M5Bala base.
 *
 * `bala` opens the interface; `bala probe [--timing n]` checks the sensors
 * headless and never drives (`bala_leds` is the same for the LED bars, its own test bin).
 * The motors are enabled at launch (`--motors-off` for automation): the controller arms itself
 * only once the robot is held upright and still, and stops when it falls. The menu can still
 * disable them. A base or an IMU that does not answer is shown on the screen and retried, never
 * an exit. The run is recorded to /sd/bala from launch to exit (bala_rec). Every way out zeroes
 * the base first.
 *
 * The bars are lit from this task, from the snapshot the interface reads: the control thread
 * never touches them.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/input.h"
#include "duneos/libdune.h"
#include "duneos/m5bala.h"

#include "bala_cli.h"
#include "bala_conf.h"
#include "bala_hw.h"
#include "bala_keys.h"
#include "bala_led_board.h"
#include "bala_led_dev.h"
#include "bala_led_remote.h"
#include "bala_led_snap.h"
#include "bala_log.h"
#include "bala_rec.h"
#include "bala_remote.h"
#include "bala_remote_net.h"
#include "bala_run.h"
#include "bala_screen.h"
#include "bala_ui.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

#define TICK_US          100000
#define BUSY_TICK_US     5000        /* a page is being streamed */
#define BATTERY_MS       2000
#define UI_PERIOD_MS     (TICK_US / 1000)
#define TELEMETRY_MS     500
#define TELEMETRY_PATH   "/tmp/bala.txt"
#define LIVE_PATH        "/tmp/bala.live"

#ifndef DUNEOS_BUILD_ID
#define DUNEOS_BUILD_ID  "unknown"
#endif

static volatile sig_atomic_t s_term;
static bala_hw_t    s_hw;
static bala_run_t   s_run;
static bala_ui_t    s_ui;
static bala_conf_t  s_conf;
static duneos_input_t s_in;
static bala_screen_t s_screen = BALA_SCREEN_MAIN;
static bool s_run_started, s_in_open;
static bala_remote_t *s_remote;
static char s_status[48];
static bala_led_dev_t *s_led;
static bala_led_batt_t s_batt;
static bala_recw_t s_recw;
static char *s_recbuf;

static void on_signal(int sig)
{
    s_term = sig;
}

void bala_klog_line(void *ctx, const char *line)
{
    (void)ctx;
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "%s\n", line);
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, buf, (size_t)n);
    close(fd);
}

static void led_free(void)
{
    bala_led_board_free(s_led);
    s_led = NULL;
}

static void klog_zero(const char *reason)
{
    char line[64];
    snprintf(line, sizeof(line), "bala: motors 0 (%s)", reason);
    bala_klog_line(NULL, line);
}

static void say(const char *s)
{
    (void)write(STDOUT_FILENO, s, strlen(s));
}

void bala_out_line(void *octx, const char *line)
{
    (void)octx;
    say(line);
    say("\r\n");
}

static char s_conf_note[48];
static bool s_conf_blocks_launch;

static void load_conf(void)
{
    s_conf = bala_conf_default();
    char path[64];
    if (duneos_data_path_lookup("bala", "bala.conf", path, sizeof(path)) != 0) return;
    int rc = -EIO;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        char buf[BALA_CONF_TEXT_MAX + 2];
        int n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n == 0) return;
        if (n > 0) {
            buf[n] = '\0';
            rc = bala_conf_load(&s_conf, buf, (size_t)n, s_conf_note, sizeof(s_conf_note));
        }
    }
    if (rc < 0 && !s_conf_note[0]) snprintf(s_conf_note, sizeof(s_conf_note), "refused: file not readable");
    char say[BALA_UI_FIELD_LEN];
    s_conf_blocks_launch = bala_conf_blocks_launch(rc, s_conf_note, say, sizeof(say));
    if (s_conf_note[0]) {
        char line[80];
        snprintf(line, sizeof(line), "bala: bala.conf %s", s_conf_note);
        bala_klog_line(NULL, line);
    }
    if (s_conf_blocks_launch) snprintf(s_status, sizeof(s_status), "%s", say);
}

static const char *write_conf(const bala_conf_t *c)
{
    char path[64], buf[BALA_CONF_TEXT_MAX];
    if (duneos_data_path("bala", "bala.conf", path, sizeof(path)) != 0) return "save failed: no /data";
    int n = bala_conf_write(c, buf, sizeof(buf));
    if (n < 0) return "save failed";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return "save failed";
    int w = (int)write(fd, buf, (size_t)n);
    close(fd);
    if (w != n) return "save failed";
    if (c != &s_conf) s_conf = *c;
    return "settings saved";
}

static bool balancing(const bala_run_snap_t *s)
{
    return s->s.mode == BALA_ARMING || s->s.mode == BALA_RUN;
}

static int mdeg(float deg)
{
    float t = deg * 1000.0f;
    return (int)(t >= 0.0f ? t + 0.5f : t - 0.5f);
}

/* The menu saves the trim, the learn switch and the gain; the capture only the balance point a
 * person held the robot at: every other key stays as it was. */
static const char *save_conf(const bala_run_snap_t *s, bool capture)
{
    if (!bala_conf_save_allowed(balancing(s))) return "save refused: balancing";
    bala_conf_t c = s_conf;
    if (capture) {
        c.trim_mdeg = mdeg(s->cap_deg);
    } else {
        c.trim_mdeg = mdeg(s->user_trim_deg);
        c.learn_trim = s->learn_trim;
        c.gain_pct = s->gain_pct;
    }
    return write_conf(&c);
}

static bool write_telemetry(const bala_run_snap_t *s)
{
    char line[BALA_LOG_LINE_MAX];
    int n = bala_log_line(&s->s, line, sizeof(line));
    if (n <= 0) return true;
    int fd = open(TELEMETRY_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    int w = (int)write(fd, line, (size_t)n);
    close(fd);
    return w == n;
}

static int rec_mkdir(void *ctx, const char *path)
{
    (void)ctx;
    return mkdir(path, 0755) == 0 ? 0 : -errno;
}

static bool rec_is_dir(void *ctx, const char *path)
{
    (void)ctx;
    struct stat st;
    return stat(path, &st) == 0;
}

static int rec_open(void *ctx, const char *path)
{
    (void)ctx;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    return fd >= 0 ? fd : -errno;
}

static int rec_write(void *ctx, int fd, const void *buf, size_t n)
{
    (void)ctx;
    ssize_t w = write(fd, buf, n);
    return w >= 0 ? (int)w : -errno;
}

static int rec_close(void *ctx, int fd)
{
    (void)ctx;
    return close(fd) == 0 ? 0 : -errno;
}

static int rec_reopen(void *ctx, int fd, const char *path)
{
    (void)ctx;
    if (close(fd) != 0) return -errno;
    int n = open(path, O_WRONLY | O_APPEND);
    return n >= 0 ? n : -errno;
}

static int      s_live_fd = -1;
static unsigned s_live_len, s_live_cap;
static bool     s_live_warned;

/* /tmp takes a new chunk only while the heap stays above its reserve, and the app's pool has been
 * taken from that heap by the time app_main runs: the file is made as early as the config is
 * known. When it still has no room the klog says so; creating it by hand before the launch is the
 * way round. */
static void live_open(void)
{
    if (s_conf.live_kb <= 0) return;
    s_live_cap = (unsigned)s_conf.live_kb * 1024u;
    s_live_fd = open(LIVE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (s_live_fd < 0) bala_klog_line(NULL, "bala: live file not opened");
}

/* The live file is a RAM file of at most live_kb: past that it starts over with the newest rows,
 * dropping the oldest, and a reader that follows it (`tail -f`) carries on from the new start. */
static void rec_live(void *ctx, const void *buf, size_t n)
{
    (void)ctx;
    if (s_live_fd < 0) return;
    const char *p = buf;
    if (s_live_len + n > s_live_cap) {
        close(s_live_fd);
        s_live_fd = open(LIVE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        s_live_len = 0;
        if (s_live_fd < 0) return;
        size_t cut = bala_live_cut(p, n);
        p += cut;
        n -= cut;
    }
    if (write(s_live_fd, p, n) == (ssize_t)n) {
        s_live_len += (unsigned)n;
        return;
    }
    s_live_len = s_live_cap;
    if (!s_live_warned) bala_klog_line(NULL, "bala: live file: no room in /tmp");
    s_live_warned = true;
}

static void rec_flags(void)
{
    s_ui.no_sd = s_recw.state == BALA_REC_SKIPPED;
    s_ui.rec_failed = s_recw.state == BALA_REC_FAILED;
}

static void rec_start(void)
{
    static const bala_rec_io_t io = { NULL, rec_is_dir, rec_mkdir, rec_open, rec_write, rec_close, bala_klog_line,
                                      rec_live, rec_reopen };
    s_recbuf = malloc(bala_rec_buf_bytes(&s_conf));
    if (!s_recbuf) {
        bala_klog_line(NULL, "bala: rec failed: alloc errno 12");
        return;
    }
    bala_recw_init(&s_recw, &io, &s_conf, s_run.cfg.K, DUNEOS_BUILD_ID, bala_run_ring(&s_run), s_recbuf);
    bala_recw_note(&s_recw, s_conf_note);
    bala_recw_open(&s_recw);
    rec_flags();
}

/* The pool may be too short for the remote's state: bala then runs with the remote off. */
static void show_remote(char *buf, size_t n)
{
    if (s_remote) bala_ui_remote(&s_ui, bala_remote_row(s_remote, buf, n), s_remote->enabled);
    else bala_ui_remote(&s_ui, "remote: no memory", false);
}

static void leave(const char *reason, int code, const char *message)
{
    if (s_remote) {
        bala_remote_shutdown(s_remote, reason);
        bala_remote_net_close();
    }
    if (s_run_started) bala_run_stop(&s_run);
    if (s_hw.base_fd >= 0) (void)m5bala_stop(s_hw.base_fd);
    if (s_recbuf) bala_recw_close(&s_recw);
    if (s_live_fd >= 0) close(s_live_fd);
    if (s_live_cap) unlink(LIVE_PATH);
    if (s_run_started) bala_run_free(&s_run);
    free(s_recbuf);
    klog_zero(reason);
    if (message) { say(message); say("\r\n"); }
    led_free();
    if (s_ui.ui) bala_ui_close(&s_ui);
    if (s_in_open) duneos_input_close(&s_in);
    bala_hw_close(&s_hw);
    duneos_exit(code);
}

static void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%s", text);
    bala_ui_status(&s_ui, s_status);
}

static void back_to_main(const bala_run_snap_t *s, uint32_t now_ms)
{
    s_screen = BALA_SCREEN_MAIN;
    bala_ui_main(&s_ui, s, now_ms, true);
}

static void disable_motors(void)
{
    bala_run_set_enabled(&s_run, false);
    klog_zero("disable");
}

static void do_menu(int id, const bala_run_snap_t *s, uint32_t now_ms)
{
    switch (id) {
    case BALA_M_ENABLE:
        if (s->s.motors_on) {
            disable_motors();
            back_to_main(s, now_ms);
        } else {
            s_screen = BALA_SCREEN_CONFIRM_ENABLE;
            bala_ui_confirm(&s_ui);
        }
        return;
    case BALA_M_TRIM_UP:   bala_run_trim_step(&s_run, 1); break;
    case BALA_M_TRIM_DOWN: bala_run_trim_step(&s_run, -1); break;
    case BALA_M_LEARN:     bala_run_set_learn(&s_run, !s->learn_trim); break;
    case BALA_M_SAVE:      set_status(save_conf(s, false)); break;
    case BALA_M_REMOTE:
        if (s_remote) bala_remote_switch(s_remote, !s_remote->enabled, "menu");
        break;
    case BALA_M_EXIT:
        leave("exit", 0, NULL);
        return;
    default:
        break;
    }
    back_to_main(s, now_ms);
}

static void on_intent(const duneos_intent_t *it, const bala_run_snap_t *s, uint32_t now_ms)
{
    bala_action_t act = bala_keys_map(s_screen, balancing(s), s->s.motors_on, it->kind);
    switch (act) {
    case BALA_ACT_NONE:
        break;
    case BALA_ACT_TRIM_DOWN:
        bala_run_trim_step(&s_run, -1);
        break;
    case BALA_ACT_TRIM_UP:
        bala_run_trim_step(&s_run, 1);
        break;
    case BALA_ACT_OPEN_MENU:
        s_screen = BALA_SCREEN_MENU;
        bala_ui_menu_open(&s_ui, s);
        bala_ui_menu_draw(&s_ui);
        break;
    case BALA_ACT_MENU_PREV:
    case BALA_ACT_MENU_NEXT:
    case BALA_ACT_MENU_SELECT: {
        int r = ui_action_menu_intent(&s_ui.menu, it);
        if (r == UI_ACTION_MENU_MOVED) bala_ui_menu_draw(&s_ui);
        else if (r >= 0) do_menu(r, s, now_ms);
        break;
    }
    case BALA_ACT_MENU_CLOSE:
    case BALA_ACT_CANCEL:
        back_to_main(s, now_ms);
        break;
    case BALA_ACT_CONFIRM:
        bala_run_set_enabled(&s_run, true);
        back_to_main(s, now_ms);
        break;
    case BALA_ACT_DISABLE_MOTORS:
        disable_motors();
        back_to_main(s, now_ms);
        break;
    case BALA_ACT_EXIT:
        leave("exit", 0, NULL);
        break;
    case BALA_ACT_CAPTURE:
        bala_run_capture(&s_run);
        set_status("capturing: hold still");
        break;
    }
}

static int run_probe(int argc, char **argv)
{
    (void)bala_hw_open(&s_hw);
    if (s_hw.base_fd < 0) {
        say("bala: no I2C bus\r\n");
        return 2;
    }
    bala_hw_ops_t ops = bala_hw_ops(&s_hw);
    int rc = bala_cli_probe(&ops, argc, argv, bala_out_line, NULL);
    (void)m5bala_stop(s_hw.base_fd);
    bala_hw_close(&s_hw);
    return rc;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8], *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 8);
    s_hw.base_fd = -1;

    bool remote_flag = false, motors_off = false;
    int port_arg = 0;
    if (argc >= 2) {
        if (bala_cli_is_probe(argc, argv)) duneos_exit(run_probe(argc, argv));
        if (bala_cli_remote_args(argc, argv, &remote_flag, &port_arg, &motors_off) != 0) {
            say("usage: bala [probe | [--motors-off] [--remote [--port <n>]]]\r\n");
            duneos_exit(2);
        }
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    load_conf();
    live_open();

    int rc = bala_hw_open_bus(&s_hw);
    if (rc != 0) leave("start", 3, "bala: no I2C bus");

    if (bala_ui_open(&s_ui) != 0) leave("start", 10, "bala: no display");
    if (duneos_input_open(&s_in) != 0) leave("start", 11, "bala: no input");
    s_in_open = true;
    if (s_status[0]) bala_ui_status(&s_ui, s_status);

    rc = bala_run_start(&s_run, &s_hw, &s_conf);
    if (rc == BALA_RUN_ERR_REC) {
        char msg[80];
        snprintf(msg, sizeof(msg), "bala: no memory for the recording (%u B), not arming",
                 bala_rec_ring_samples(&s_conf) * (unsigned)sizeof(bala_rec_sample_t));
        bala_klog_line(NULL, msg);
        leave("start", 4, msg);
    }
    if (rc != 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), "bala: cannot start the control thread (%d)", rc);
        bala_klog_line(NULL, msg);
        leave("start", 4, msg);
    }
    s_run_started = true;
    if (!motors_off && !s_conf_blocks_launch) bala_run_set_enabled(&s_run, true);
    rec_start();

    s_remote = bala_remote_net_init(&s_run, (uint16_t)(port_arg ? port_arg : s_conf.remote_port));
    if (s_remote && (remote_flag || s_conf.remote)) bala_remote_switch(s_remote, true, "start");
    char remote_row[BALA_UI_FIELD_LEN];
    int battery = -1;
    uint32_t last_battery = 0;

    s_led = bala_led_board_new(s_conf.leds, s_conf.led_brightness);
    bala_led_in_t lin;
    memset(&lin, 0, sizeof(lin));
    bala_led_board_theme(&lin.accent, &lin.fg, &lin.accent_back);
    if (s_led) bala_led_dev_open(s_led, bala_led_mono_ms());

    bala_run_snap_t snap;
    bala_run_snapshot(&s_run, &snap);
    show_remote(remote_row, sizeof(remote_row));
    bala_ui_main(&s_ui, &snap, 0, true);
    uint32_t last_tel = 0, last_ui = 0;
    bala_mode_t prev_mode = snap.s.mode;
    bool gains_shown = false, tel_failed = false;
    bala_cap_t prev_cap = BALA_CAP_NONE;
    uint32_t loop_on_ms = 0, loop_last_ms = bala_led_mono_ms();

    for (;;) {
        if (s_term) leave("stop", 0, NULL);

        int ifd = duneos_input_fd(&s_in);
        fd_set rf, wf;
        FD_ZERO(&rf);
        FD_ZERO(&wf);
        FD_SET(ifd, &rf);
        int maxfd = ifd;
        bala_remote_net_fds(&rf, &wf, &maxfd);
        uint32_t wait_ms = s_led ? bala_led_dev_wait_ms(s_led, bala_led_mono_ms(), UI_PERIOD_MS) : UI_PERIOD_MS;
        if (bala_remote_net_busy() && wait_ms > BUSY_TICK_US / 1000) wait_ms = BUSY_TICK_US / 1000;
        struct timeval tv = { 0, (long)wait_ms * 1000L };
        int ready = duneos_input_select(maxfd + 1, &rf, &tv);
        uint32_t now_ms = bala_led_mono_ms();

        bala_run_snapshot(&s_run, &snap);
        if (s_recbuf) {
            bala_recw_service(&s_recw);
            rec_flags();
        }

        if (now_ms - last_battery >= BATTERY_MS || last_battery == 0) {
            last_battery = now_ms ? now_ms : 1;
            battery = bala_remote_net_battery();
        }
        if (s_remote) bala_remote_set_status(s_remote, &snap, battery);
        if (ready >= 0) (void)bala_remote_net_service(&rf, &wf);

        if (ready > 0 && FD_ISSET(ifd, &rf)) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
            for (int i = 0; i < n; i++) {
                on_intent(&it[i], &snap, now_ms);
                bala_run_snapshot(&s_run, &snap);
            }
        }

        /* The control thread ends the balancing at the limit; this is the second net, from this loop's own count. */
        if (snap.s.mode == BALA_RUN) loop_on_ms += now_ms - loop_last_ms;
        loop_last_ms = now_ms;
        if (snap.limit_hit || bala_conf_limit_reached(&s_conf, loop_on_ms)) {
            bala_run_set_enabled(&s_run, false);
            leave("time", 0, "run time up");
        }

        if (snap.cap != prev_cap) {
            prev_cap = snap.cap;
            const char *why = bala_screen_capture(snap.cap);
            if (why) set_status(snap.cap == BALA_CAP_OK ? save_conf(&snap, true) : why);
        }
        if (snap.gains_failed && !gains_shown) {
            set_status("gains: no solution, not arming");
            gains_shown = true;
        }

        if (snap.s.mode != prev_mode && snap.s.mode == BALA_FALLEN) {
            klog_zero(snap.s.fault != BALA_FAULT_NONE ? bala_fault_name(snap.s.fault) : "fall");
            if (s_recbuf) bala_recw_sync(&s_recw);
        }
        prev_mode = snap.s.mode;

        if (s_remote) {
            bala_remote_tick(s_remote);
            snap.s.remote = (uint8_t)bala_remote_code(s_remote);
            snap.s.rcmd = s_remote->cmds;
            snap.s.rrej = s_remote->rej;
        }
        show_remote(remote_row, sizeof(remote_row));

        bala_led_in_from_snap(&lin, &snap);
        bala_led_board_battery(&s_batt, &lin);
        lin.now_ms = now_ms;
        if (s_remote) bala_led_in_remote(&lin, s_remote, now_ms);
        if (s_led) {
            (void)bala_led_dev_tick(s_led, &lin, now_ms);
            if (bala_led_dev_busy_notice(s_led)) set_status("leds: busy");
        }

        if (ready > 0 || now_ms - last_ui >= UI_PERIOD_MS) {
            last_ui = now_ms;
            if (s_screen == BALA_SCREEN_MAIN) {
                ui_statusbar_top_poll(s_ui.ui, "Bala");
                bala_ui_main(&s_ui, &snap, now_ms, false);
            }
        }
        if (now_ms - last_tel >= TELEMETRY_MS) {
            last_tel = now_ms;
            snap.s.led = bala_led_state_name(bala_led_classify(&lin));
            if (!write_telemetry(&snap) && !tel_failed) {
                tel_failed = true;
                set_status("no /tmp/bala.txt: create it first");
            }
        }
    }
}
