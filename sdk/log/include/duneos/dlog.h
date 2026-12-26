#pragma once
/*
 * dlog — DuneOS userspace logger (ADR 038).
 *
 * The userspace counterpart to klog: where klog is the kernel's dmesg ring, dlog is a
 * file-backed syslog for apps. Each app logs to its own file, as Linux apps log to
 * /var/log:
 *
 *   /sd/var/log/<app>.log   when an SD card is mounted
 *
 * Without a card there is no log file: a line on the internal flash costs an erase, so
 * warnings and errors go to the kernel ring (read them with `dmesg` or `logread`) and the
 * rest is dropped. dlog picks the backend at dlog_open(). A line is the BSD syslog one,
 * "Mmm dd hh:mm:ss <host> <app>[<pid>]: <msg>" (<duneos/logfmt.h>); the host is the
 * first line of /etc/hostname. The file does not depend on `syslogd`: dlog rotates it
 * itself to <app>.log.0 at 64 KiB. `logread` reads these files.
 *
 * A daemon that runs for the whole session pulls $SDK/log/dlog_ring.c instead (same calls):
 * it keeps no file, sends warnings and errors to the kernel ring tagged with its name and
 * drops the rest, as a Linux daemon leaves its log to syslogd, which copies the ring to the
 * card. It needs no dlog_open() (the kernel names the writer). $SDK/log/logfmt.c is added for
 * log_repeat_failed().
 *
 * Pull into an app with, in duneos.yaml:
 *     sources:
 *       - $SDK/log/dlog.c
 *     permissions: 96      # FS_READ (32) | FS_WRITE (64)
 *
 * Each dlog() call open-append-closes the file. Not async-signal-safe; call from normal code.
 */

typedef enum {
    DLOG_ERR   = 0,
    DLOG_WARN  = 1,
    DLOG_INFO  = 2,
    DLOG_DEBUG = 3,
} dlog_level_t;

/* Resolve the backend dir and bind this app's logfile name. Returns 0, or -1 on
 * a bad/empty name. Safe to call once at startup; subsequent calls re-bind. */
int  dlog_open(const char *app_name);

/* Append one timestamped line. No-op if dlog_open() was not called. */
void dlog(dlog_level_t level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Stop logging (further dlog() calls become no-ops until dlog_open() again). */
void dlog_close(void);

#define DLOGE(...) dlog(DLOG_ERR,   __VA_ARGS__)
#define DLOGW(...) dlog(DLOG_WARN,  __VA_ARGS__)
#define DLOGI(...) dlog(DLOG_INFO,  __VA_ARGS__)
#define DLOGD(...) dlog(DLOG_DEBUG, __VA_ARGS__)

/* dlog() that writes only when the backend is /sd and costs nothing otherwise: for a
 * line sent once per frame, per run or per navigation, which must never wear the
 * internal flash of a board with no card (TEMBED-UI-02). Warnings and errors keep
 * dlog(), which sends them to the kernel ring when there is no card. Evaluates nothing when it is off. */
extern int dlog_on_sd;
#define dlog_sd(level, ...) do { if (dlog_on_sd) dlog(level, __VA_ARGS__); } while (0)
#define DLOGW_SD(...) dlog_sd(DLOG_WARN,  __VA_ARGS__)
#define DLOGI_SD(...) dlog_sd(DLOG_INFO,  __VA_ARGS__)
#define DLOGD_SD(...) dlog_sd(DLOG_DEBUG, __VA_ARGS__)
