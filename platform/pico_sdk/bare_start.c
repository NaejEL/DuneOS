#include "board_config.h"
#include "bare.h"
#include "bare_internal.h"
#include "bare_log.h"
#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/resets.h"

static int same_text(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static bare_run_t run_now;

void bare_run_begin(void)
{
    bare_run_t r = { 0 };
    bare_copy_text(r.image, sizeof r.image, bare_image_name());
    run_now = r;
    bare_run_store(&r);
}

void bare_run_test(const char *name)
{
    bare_copy_text(run_now.test, sizeof run_now.test, name);
    bare_run_store(&run_now);
}

const char *bare_run_test_name(void)
{
    return run_now.test[0] ? run_now.test : "(none)";
}

void bare_run_end(uint32_t run, uint32_t failed)
{
    run_now.run = run;
    run_now.failed = failed;
    run_now.done = 1;
    bare_run_store(&run_now);
}

/* A hang is reported only when this image's own heartbeat state was kept: the boot ROM reboots a RAM image through the
 * watchdog too, and that first boot has no state (or the state of the image it replaced), so it says nothing. */
static int report_previous_run(const rp2350_info_t *info)
{
    bare_run_t run;
    int have_run = bare_run_load(&run);
    if (have_run)
        bare_printf("previous run of %s: %s", run.image, run.done ? "finished" : "did not finish");
    if (have_run && run.done)
        bare_printf(", %u tests, %u failed, the last test started was %s\r\n", run.run, run.failed,
                    run.test[0] ? run.test : "(none)");
    else if (have_run)
        bare_printf(", the last test started was %s\r\n", run.test[0] ? run.test : "(none)");
    bare_report_t r;
    if (bare_report_take(&r)) {
        bare_report_print(&r);
        return 1;
    }
    if (!(info->wdt_reason & 3u))
        return 0;
    bare_kept_state_t st;
    if (!bare_kept_state_load(&st))
        return 0;
    bare_kept_state_clear();
    if (!same_text(st.image, bare_image_name())) {
        bare_printf("the watchdog reset came from loading this image over %s: not a hang\r\n", st.image);
        return 0;
    }
    bare_printf("\r\n=== HANG REPORT ===\r\nthe watchdog fired with no fault recorded\r\n");
    bare_printf("last check at %u ms: heartbeat core0 %u core1 %u, registered %x, fresh %x\r\n", st.uptime_ms,
                st.beat[0], st.beat[1], st.registered, st.feed_ok);
    for (unsigned c = 0; c < 2; c++)
        if ((st.registered & ~st.feed_ok) & (1u << c))
            bare_printf("core %u stopped beating: probably its interrupt stack or a lockup\r\n", c);
    return 1;
}

/* A report printed here is read by a PC that is not connected yet: the image would start again at once, and if it
 * crashes before its USB is up the PC would never see the report. The reporter stays and serves USB until a command
 * arrives or REPORTER_HOLD_MS pass. */
#define REPORTER_HOLD_MS 10000u

static void hold_reporter(void)
{
    unsigned served = bare_console_command_count();
    uint32_t end = bare_uptime_ms() + REPORTER_HOLD_MS;
    bare_printf("reporter: waiting %u s for a command, then the image starts\r\n", REPORTER_HOLD_MS / 1000u);
    while ((int32_t)(end - bare_uptime_ms()) > 0 && bare_console_command_count() == served) {
        bare_core_beat(0);
        bare_usb_poll();
    }
}

void bare_start(void)
{
    bare_log_reset();
    rp2350_info_t info;
    rp2350_info_read(&info);
    rp2350_unreset(RESETS_RESET_TIMER0_BITS);
    bare_clocks_init();
    bare_console_init();
    bare_print("\r\nDuneOS bare image, RP2350\r\n");
    bare_printf("board %s\r\n", DUNEOS_BOARD_NAME);
    bare_printf("chip id %08x, revision %u, boot ROM %u\r\n", info.chip_id, info.revision, info.rom_version);
    bare_printf("reset cause: %s (POWMAN %08x, watchdog reason %u)\r\n", rp2350_reset_cause(&info),
                info.reset_bits, info.wdt_reason);
    int reported = report_previous_run(&info);
    bare_watchdog_arm();
    if (reported)
        hold_reporter();
    bare_main();
}
