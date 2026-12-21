/*
 * bala — a self-balancing app for the M5Stack Core on the M5Bala base.
 *
 * `bala` opens the interface; `bala probe [--watch s] [--timing n]` checks the sensors
 * headless and never drives (`bala_leds` is the same for the LED bars, its own test bin).
 * The motors start disabled on every launch, and only a person at the device enables them
 * (menu, then a confirmation). Every way out zeroes the base first.
 *
 * The bars are lit from this task, from the snapshot the interface reads: the control thread
 * never touches them.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/input.h"
#include "duneos/libdune.h"
#include "duneos/m5bala.h"

#include "bala_calib.h"
#include "bala_cli.h"
#include "bala_conf.h"
#include "bala_hw.h"
#include "bala_keys.h"
#include "bala_led_board.h"
#include "bala_led_dev.h"
#include "bala_led_remote.h"
#include "bala_led_snap.h"
#include "bala_log.h"
#include "bala_remote.h"
#include "bala_remote_net.h"
#include "bala_run.h"
#include "bala_ui.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

#define TICK_US          100000
#define BUSY_TICK_US     5000        /* a page is being streamed */
#define BATTERY_MS       2000
#define UI_PERIOD_MS     (TICK_US / 1000)
#define TELEMETRY_MS     500
#define TELEMETRY_PATH   "/tmp/bala.txt"
#define FAULT_DIR        "/sd/bala"
#define FAULT_FILES_MAX  99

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

static void on_signal(int sig)
{
    s_term = sig;
}

void bala_klog_line(void *ctx, const char *line)
{
    (void)ctx;
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "%s\n", line);
    int fd = open("/dev/klog", O_WRONLY);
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

static void load_conf(void)
{
    s_conf = bala_conf_default();
    char path[64];
    if (duneos_data_path_lookup("bala", "bala.conf", path, sizeof(path)) != 0) return;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    char buf[640];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    (void)bala_conf_parse(&s_conf, buf);
}

static const char *save_conf(const bala_run_snap_t *s)
{
    if (!bala_conf_save_allowed(s->s.mode == BALA_ARMING || s->s.mode == BALA_RUN)) return "save refused: balancing";
    bala_conf_t c = s_conf;
    float t = s->user_trim_deg * 1000.0f;
    c.trim_mdeg = (int)(t >= 0.0f ? t + 0.5f : t - 0.5f);
    c.learn_trim = s->learn_trim;
    char path[64], buf[640];
    if (duneos_data_path("bala", "bala.conf", path, sizeof(path)) != 0) return "save failed: no /data";
    int n = bala_conf_write(&c, buf, sizeof(buf));
    if (n < 0) return "save failed";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return "save failed";
    int w = (int)write(fd, buf, (size_t)n);
    close(fd);
    if (w != n) return "save failed";
    s_conf = c;
    return "settings saved";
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

static const char *dump_recorder(void)
{
    struct stat st;
    if (stat("/sd", &st) != 0) return "no SD: fault log skipped";
    (void)mkdir(FAULT_DIR, 0755);
    char path[40];
    int fd = -1;
    for (unsigned n = 0; n <= FAULT_FILES_MAX && fd < 0; n++) {
        if (bala_rec_path(n, path, sizeof(path)) < 0) break;
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    }
    if (fd < 0) return "fault log failed";
    const bala_rec_t *r = bala_run_rec(&s_run);
    if (!r) {
        close(fd);
        return "fault log failed";
    }
    char row[120];
    int n = bala_rec_csv_header(row, sizeof(row));
    if (n > 0) (void)write(fd, row, (size_t)n);
    for (unsigned i = 0; i < bala_rec_count(r); i++) {
        n = bala_rec_csv_row(r, i, row, sizeof(row));
        if (n > 0) (void)write(fd, row, (size_t)n);
    }
    close(fd);
    return "fault log saved";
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
    if (s_run_started) {
        bala_run_stop(&s_run);
        char loop[BALA_LOOP_LINE_BYTES];
        (void)bala_run_loop_line(&s_run, loop, sizeof(loop));
        bala_klog_line(NULL, loop);
    }
    if (s_hw.base_fd >= 0) (void)m5bala_stop(s_hw.base_fd);
    klog_zero(reason);
    if (message) { say(message); say("\r\n"); }
    led_free();
    if (s_ui.ui) bala_ui_close(&s_ui);
    if (s_in_open) duneos_input_close(&s_in);
    bala_hw_close(&s_hw);
    duneos_exit(code);
}

static void say_pool_free(void)
{
    duneos_proc_mem_t p[8];
    int n = duneos_supervisor_list_mem(p, 8);
    for (int i = 0; i < n; i++) {
        if (strcmp(p[i].name, "bala") != 0) continue;
        char line[64];
        snprintf(line, sizeof(line), "bala: pool %u of %u B free after the recorder",
                 (unsigned)(p[i].heap_size - p[i].heap_used), (unsigned)p[i].heap_size);
        bala_klog_line(NULL, line);
        say(line);
        say("\r\n");
        return;
    }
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
            bala_ui_confirm(&s_ui, BALA_CONFIRM_ENABLE);
        }
        return;
    case BALA_M_TRIM_UP:   bala_run_trim_step(&s_run, 1); break;
    case BALA_M_TRIM_DOWN: bala_run_trim_step(&s_run, -1); break;
    case BALA_M_LEARN:     bala_run_set_learn(&s_run, !s->learn_trim); break;
    case BALA_M_SAVE:      set_status(save_conf(s)); break;
    case BALA_M_WHEEL:
        if (!s->s.motors_on) {
            set_status("wheel test: enable motors first");
            break;
        }
        s_screen = BALA_SCREEN_CONFIRM_WHEEL;
        bala_ui_confirm(&s_ui, BALA_CONFIRM_WHEEL);
        return;
    case BALA_M_REMOTE:
        if (s_remote) bala_remote_switch(s_remote, !s_remote->enabled, "menu");
        break;
    case BALA_M_EXIT:
        leave("exit", 0, NULL);
        return;
    default:
        if (id >= BALA_M_TRICK_R90 && id <= BALA_M_TRICK_STEP_B) {
            static const bala_trick_id_t map[] = { BALA_TRICK_TURN_R90, BALA_TRICK_TURN_L90, BALA_TRICK_TURN_R180,
                                                   BALA_TRICK_TURN_L180, BALA_TRICK_SPIN_R360, BALA_TRICK_STEP_FWD,
                                                   BALA_TRICK_STEP_BACK };
            bala_run_trick(&s_run, map[id - BALA_M_TRICK_R90]);
            usleep(40000);
            bala_run_snap_t after;
            bala_run_snapshot(&s_run, &after);
            const char *why = bala_ui_trick_reason(after.trick_reason);
            set_status(why ? why : "trick started");
        }
        break;
    }
    back_to_main(s, now_ms);
}

static void on_intent(const duneos_intent_t *it, const bala_run_snap_t *s, uint32_t now_ms)
{
    bool balancing = s->s.mode == BALA_ARMING || s->s.mode == BALA_RUN;
    bala_action_t act = bala_keys_map(s_screen, balancing, s->s.motors_on, it->kind);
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
        if (s_screen == BALA_SCREEN_CONFIRM_ENABLE) bala_run_set_enabled(&s_run, true);
        else bala_run_wheel_test(&s_run);
        back_to_main(s, now_ms);
        break;
    case BALA_ACT_DISABLE_MOTORS:
        disable_motors();
        back_to_main(s, now_ms);
        break;
    case BALA_ACT_EXIT:
        leave("exit", 0, NULL);
        break;
    }
}

static int run_probe(int argc, char **argv)
{
    bala_conf_t conf = bala_conf_default();
    (void)bala_hw_open(&s_hw);
    if (s_hw.base_fd < 0) {
        say("bala: no I2C bus\r\n");
        return 2;
    }
    bala_hw_ops_t ops = bala_hw_ops(&s_hw);
    int rc = bala_cli_probe(&ops, &conf.frame, argc, argv, bala_out_line, NULL);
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

    bool remote_flag = false;
    int port_arg = 0;
    if (argc >= 2) {
        if (bala_cli_is_probe(argc, argv)) duneos_exit(run_probe(argc, argv));
        if (bala_cli_remote_args(argc, argv, &remote_flag, &port_arg) != 0) {
            say("usage: bala [probe | --remote [--port <n>]]\r\n");
            duneos_exit(2);
        }
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    load_conf();

    int rc = bala_hw_open(&s_hw);
    if (rc != 0) leave("start", 3, "bala: IMU or base missing (try `bala probe`)");

    if (bala_ui_open(&s_ui) != 0) leave("start", 10, "bala: no display");
    if (duneos_input_open(&s_in) != 0) leave("start", 11, "bala: no input");
    s_in_open = true;

    rc = bala_run_start(&s_run, &s_hw, &s_conf);
    if (rc == BALA_RUN_ERR_REC) {
        char msg[80];
        snprintf(msg, sizeof(msg), "bala: no memory for the fault recorder (%u B), not arming", BALA_REC_BYTES);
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
    say_pool_free();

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
    if (snap.s.mode == BALA_CALIB) set_status(BALA_CALIB_HINT);
    uint32_t last_tel = 0, last_ui = 0;
    bala_mode_t prev_mode = snap.s.mode;
    bool wheel_shown = false, gains_shown = false, tel_failed = false, calib_shown = false;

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
        if (snap.calib_failed && !calib_shown) {
            char msg[BALA_CALIB_MSG_BYTES];
            (void)bala_calib_msg(msg, sizeof(msg), BALA_CALIB_MAX_P2P_RADS);
            bala_klog_line(NULL, msg);
            set_status("gyro not still: set down, press a key");
            calib_shown = true;
        }
        if (!snap.calib_failed) calib_shown = false;
        if (snap.failed) leave(snap.fail_reason ? snap.fail_reason : "fault", 5, "bala: control thread stopped");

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
                if (snap.calib_failed) {
                    bala_run_calib_retry(&s_run);
                    set_status(BALA_CALIB_HINT);
                    continue;
                }
                on_intent(&it[i], &snap, now_ms);
                bala_run_snapshot(&s_run, &snap);
            }
        }

        if (snap.rec_ready) {
            set_status(dump_recorder());
            bala_run_rec_done(&s_run);
        }
        if (snap.wheel.done && !wheel_shown) {
            snprintf(s_status, sizeof(s_status), "wheels: dead %d, %d/%d/%d c/s", snap.wheel.pwm_dead,
                     snap.wheel.cps[0], snap.wheel.cps[1], snap.wheel.cps[2]);
            bala_ui_status(&s_ui, s_status);
            wheel_shown = true;
        }
        if (snap.wheel_busy) wheel_shown = false;
        if (snap.gains_failed && !gains_shown) {
            set_status("gains: no solution, not arming");
            gains_shown = true;
        }

        if (snap.s.mode != prev_mode && (snap.s.mode == BALA_FALLEN || snap.s.mode == BALA_FAULT))
            klog_zero(snap.s.mode == BALA_FAULT ? "fault" : "fall");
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
