/*
 * bala — a self-balancing app for the M5Stack Core on the M5Bala base.
 *
 * `bala` opens the interface; `bala probe [--watch s] [--timing n]` checks the sensors
 * headless and never drives, and `bala leds demo|watch` shows the LED bars the same way.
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

#include "duneos/ambient.h"
#include "duneos/battery_ioctl.h"
#include "duneos/bin_args.h"
#include "duneos/board.h"
#include "duneos/input.h"
#include "duneos/libdune.h"
#include "duneos/m5bala.h"
#include "duneos/ui_themes.h"

#include "bala_cli.h"
#include "bala_conf.h"
#include "bala_hw.h"
#include "bala_keys.h"
#include "bala_led_cli.h"
#include "bala_log.h"
#include "bala_run.h"
#include "bala_ui.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

#define TICK_US          100000
#define UI_PERIOD_MS     (TICK_US / 1000)
#define BATTERY_MS       2000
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
static char s_status[48];
static bala_led_dev_t *s_led;
static struct { uint32_t read_ms; bool read, valid; battery_info_t info; } s_batt;

static void on_signal(int sig)
{
    s_term = sig;
}

static uint32_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static bala_led_geom_t led_geom(void)
{
    bala_led_geom_t g;
    memset(&g, 0, sizeof(g));
#if defined(DUNEOS_LEDSTRIP_DEV) && defined(DUNEOS_LEDSTRIP_SEG_LEFT_START) && defined(DUNEOS_LEDSTRIP_SEG_RIGHT_START)
    g.n = BALA_LED_BARS;
    g.bar[0] = (led_segment_t){ DUNEOS_LEDSTRIP_SEG_LEFT_START, DUNEOS_LEDSTRIP_SEG_LEFT_LEN,
                                DUNEOS_LEDSTRIP_SEG_LEFT_REVERSE };
    g.bar[1] = (led_segment_t){ DUNEOS_LEDSTRIP_SEG_RIGHT_START, DUNEOS_LEDSTRIP_SEG_RIGHT_LEN,
                                DUNEOS_LEDSTRIP_SEG_RIGHT_REVERSE };
#endif
    return g;
}

/* NULL on a board with no bars or when the pool is full: the robot then runs unlit. */
static bala_led_dev_t *led_new(bool enabled, int brightness_pct)
{
#ifdef DUNEOS_LEDSTRIP_DEV
    bala_led_dev_t *d = malloc(sizeof(*d));
    if (!d) return NULL;
    bala_led_geom_t g = led_geom();
    bala_led_dev_init(d, &g, enabled, brightness_pct, bala_led_open_node, DUNEOS_LEDSTRIP_DEV);
    return d;
#else
    (void)enabled;
    (void)brightness_pct;
    return NULL;
#endif
}

static void led_free(void)
{
    if (!s_led) return;
    bala_led_dev_close(s_led);
    free(s_led);
    s_led = NULL;
}

enum { FALLBACK_ACCENT = 0x3b82f6, FALLBACK_FG = 0xe5e7eb };

static void theme_colours(led_rgb16_t *accent, led_rgb16_t *fg)
{
    ui_theme_def_t def;
    if (ui_theme_def_find(ui_icon_theme(), &def) == 0) {
        *accent = bala_led_color(def.accent);
        *fg = bala_led_color(def.fg);
        return;
    }
    *accent = bala_led_color(FALLBACK_ACCENT);
    *fg = bala_led_color(FALLBACK_FG);
}

/* /tmp/battery is read at most every BATTERY_MS: the IP5306 reports in 25 % steps. */
static void read_battery(bala_led_in_t *in)
{
    uint32_t now = mono_ms();
    if (!s_batt.read || now - s_batt.read_ms >= BATTERY_MS) {
        s_batt.read = true;
        s_batt.read_ms = now;
        s_batt.valid = false;
        int fd = open(AMBIENT_BATTERY_PATH, O_RDONLY);
        if (fd >= 0) {
            s_batt.valid = read(fd, &s_batt.info, sizeof(s_batt.info)) == (int)sizeof(s_batt.info);
            close(fd);
        }
    }
    in->battery_valid = s_batt.valid;
    in->battery_percent = s_batt.info.percent;
    in->battery_discharging = s_batt.info.status == BATTERY_DISCHARGING;
}

static void klog_zero(const char *reason)
{
    char line[64];
    int n = snprintf(line, sizeof(line), "bala: motors 0 (%s)\n", reason);
    int fd = open("/dev/klog", O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, line, (size_t)n);
    close(fd);
}

static void say(const char *s)
{
    (void)write(STDOUT_FILENO, s, strlen(s));
}

static void out_line(void *octx, const char *line)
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

static void leave(const char *reason, int code, const char *message)
{
    if (s_run_started) bala_run_stop(&s_run);
    if (s_hw.base_fd >= 0) (void)m5bala_stop(s_hw.base_fd);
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
    int rc = bala_cli_probe(&ops, &conf.frame, argc, argv, out_line, NULL);
    (void)m5bala_stop(s_hw.base_fd);
    bala_hw_close(&s_hw);
    return rc;
}

static uint32_t clk_now(void *ctx)
{
    (void)ctx;
    return mono_ms();
}

static void clk_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

static int run_leds(int argc, char **argv)
{
    bool demo = argc >= 3 && !strcmp(argv[2], "demo");
    bool watch = argc >= 3 && !strcmp(argv[2], "watch");
    if (!demo && !watch) {
        say(BALA_LED_USAGE "\r\n");
        return 2;
    }
    load_conf();
    bala_led_cli_t c;
    memset(&c, 0, sizeof(c));
    c.geom = led_geom();
    theme_colours(&c.accent, &c.fg);
    c.battery = read_battery;
    s_led = led_new(true, s_conf.led_brightness);
    c.dev = s_led;
    c.stop = &s_term;
    int rc;
    if (demo) {
        bala_led_clock_t clk = { NULL, clk_now, clk_sleep };
        rc = bala_led_cli_demo(&c, &clk, argc, argv, out_line, NULL);
    } else {
        rc = 1;
        if (bala_hw_open(&s_hw) == 0) rc = bala_led_cli_watch(&c, &s_run, &s_hw, &s_conf, argc, argv, out_line, NULL);
        else say("bala: IMU or base missing (try `bala probe`)\r\n");
        if (s_hw.base_fd >= 0) (void)m5bala_stop(s_hw.base_fd);
        klog_zero("leds");
        bala_hw_close(&s_hw);
    }
    led_free();
    return rc;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8], *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 8);
    s_hw.base_fd = -1;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    if (argc >= 2) {
        if (bala_led_cli_is_leds(argc, argv)) duneos_exit(run_leds(argc, argv));
        if (!bala_cli_is_probe(argc, argv)) {
            say("usage: bala [probe [--watch <s>] [--timing <n>] | leds demo|watch ...]\r\n");
            duneos_exit(2);
        }
        duneos_exit(run_probe(argc, argv));
    }

    load_conf();

    int rc = bala_hw_open(&s_hw);
    if (rc != 0) leave("start", 3, "bala: IMU or base missing (try `bala probe`)");

    if (bala_ui_open(&s_ui) != 0) leave("start", 10, "bala: no display");
    if (duneos_input_open(&s_in) != 0) leave("start", 11, "bala: no input");
    s_in_open = true;

    rc = bala_run_start(&s_run, &s_hw, &s_conf);
    if (rc != 0) leave("start", 4, "bala: cannot start the control thread");
    s_run_started = true;

    s_led = led_new(s_conf.leds, s_conf.led_brightness);
    bala_led_in_t lin;
    memset(&lin, 0, sizeof(lin));
    theme_colours(&lin.accent, &lin.fg);
    if (s_led) bala_led_dev_open(s_led, mono_ms());

    bala_run_snap_t snap;
    bala_run_snapshot(&s_run, &snap);
    bala_ui_main(&s_ui, &snap, 0, true);
    uint32_t last_tel = 0, last_ui = 0;
    bala_mode_t prev_mode = snap.s.mode;
    bool wheel_shown = false, gains_shown = false, tel_failed = false;

    for (;;) {
        if (s_term) leave("stop", 0, NULL);

        int ifd = duneos_input_fd(&s_in);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        uint32_t wait_ms = s_led ? bala_led_dev_wait_ms(s_led, mono_ms(), UI_PERIOD_MS) : UI_PERIOD_MS;
        struct timeval tv = { 0, (long)wait_ms * 1000L };
        int ready = duneos_input_select(ifd + 1, &rf, &tv);
        uint32_t now_ms = mono_ms();

        bala_run_snapshot(&s_run, &snap);
        if (snap.failed) leave(snap.fail_reason ? snap.fail_reason : "fault", 5, "bala: control thread stopped");

        if (ready > 0 && FD_ISSET(ifd, &rf)) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
            for (int i = 0; i < n; i++) {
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

        bala_led_in_from_snap(&lin, &snap);
        read_battery(&lin);
        lin.now_ms = now_ms;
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
