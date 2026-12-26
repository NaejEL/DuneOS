#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * BRICK-01: the kernel's single liveness checker (state machine in liveness.h).
 *
 * Bracket ONE elementary hardware operation (an SD command, a CDC flush), never
 * a user-level action (a copy, a scan, a format is thousands of sections):
 *
 *     int t = duneos_liveness_guard_enter("sd/xfer", DUNEOS_LIVENESS_SD_XFER_MS);
 *     ... the wait ...
 *     duneos_liveness_guard_leave(t);
 *
 * A section that goes its whole budget without progress reboots the board (a
 * battery board with its reset button under the battery cannot be power-cycled).
 * An operation that is long but advancing calls duneos_liveness_guard_progress().
 * Never bracket a wait that is allowed to be long (a shell blocking on a keypress,
 * a read on a pipe).
 */

/* One SD command through the sdspi host, busy wait included. The SD spec bounds a
 * block write's busy time at 250 ms (500 ms for SDXC) and the sdspi driver gives
 * up on its own command timeout well before this: 5 s is 10x the worst case. */
#define DUNEOS_LIVENESS_SD_XFER_MS 5000u

/* host.command_timeout_ms of the SD card. sdspi's busy poll spins on the CPU with
 * no yield for the whole command timeout (sdspi_host.c poll_busy), and the
 * TinyUSB task that runs MSC transfers outranks IDLE1: at the library's own 5 s
 * write timeout one slow block would starve IDLE1 for the whole task-watchdog
 * period (CONFIG_ESP_TASK_WDT_TIMEOUT_S, 5) and reboot the board on a card that
 * merely answers late. Kept strictly below it; a healthy card is 8x faster (the
 * SD spec's worst block write is 250 ms, 500 ms for SDXC). A card slower than
 * this fails the transfer with an I/O error instead. */
#define DUNEOS_SD_CMD_TIMEOUT_MS 2000u

/* One CDC TX queue + flush. tud_cdc_write_flush returns at once; only a wedged TinyUSB stack can hold it. A host stalling
 * the IN endpoint is a normal condition that is not allowed to reboot the board,
 * hence the section starts after the write mutex is taken and the margin is wide. */
#define DUNEOS_LIVENESS_CDC_FLUSH_MS 5000u

/* One of TinyUSB's own locks, held for a copy of a few hundred bytes at most. */
#define DUNEOS_LIVENESS_USB_LOCK_MS 5000u

/* The test-only blocking hook (CONFIG_DUNEOS_LIVENESS_TEST_HOOK). */
#define DUNEOS_LIVENESS_TEST_HOOK_MS 3000u

/* Starts the checker task. Idempotent. Call once at boot, before the first
 * bracketed path can run. */
void duneos_liveness_guard_start(void);

/* Opens a section with the budget of its operation type. Returns a token for
 * progress/leave; a non-positive token means no slot was free and the path runs
 * unguarded. */
int  duneos_liveness_guard_enter(const char *name, uint32_t budget_ms);

/* The operation advanced: its budget restarts. */
void duneos_liveness_guard_progress(int token);

void duneos_liveness_guard_leave(int token);

/* A stop pending on `app` inside a kernel section that made no progress for
 * DUNEOS_STOP_DEFER_MAX_MS: records "stop/<app>" as the section that expired and
 * reboots. Does not return. */
void duneos_liveness_guard_expire(const char *app) __attribute__((noreturn));

/* True once this guard has started a reboot, from its checker task or from
 * duneos_liveness_guard_expire() on any task: a shutdown handler tells a fault
 * restart from one somebody asked for with it. */
bool duneos_liveness_guard_rebooting(void);

/* The name of the section whose expiry rebooted the board, once, or NULL when
 * the previous reset was not one. */
const char *duneos_liveness_guard_take_boot_report(void);

#ifdef CONFIG_DUNEOS_LIVENESS_TEST_HOOK
/* Board-run hook: when /sd/.liveness_block exists it is deleted and the caller
 * then blocks inside a section that never progresses, so the board must reboot
 * and the next boot's klog must name "test/hook". */
void duneos_liveness_guard_test_hook(void);
#endif
