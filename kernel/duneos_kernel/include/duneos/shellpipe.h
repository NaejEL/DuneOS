#pragma once

#include <stddef.h>
#include <sys/types.h>

/*
 * /dev/shellpipe — a sink-backed character device for live-streaming a captured
 * app's stdout to its shell (ADR: captured-output streaming).
 *
 * A shell that runs an app captured registers a sink, then the loader points the
 * app's fd 1 at /dev/shellpipe. Every write the app makes is handed to the sink
 * as it happens — no /tmp spool, no read-back, no whole-output buffer. The sink
 * runs in the shell's own task (captured apps share it), so it may re-enter the
 * VFS to write to the console or render into a textview.
 */

/* Invoked with successive chunks of the captured app's output. Not NUL-
 * terminated; `len` is authoritative. `ctx` is the pointer passed to the setter. */
typedef void (*duneos_shell_sink_fn)(const char *data, int len, void *ctx);

/* Route /dev/shellpipe writes to `sink` (NULL discards). Set before a streamed
 * captured run and cleared after; not nestable — captured runs don't nest.
 * Only writes made by the task that set the sink are forwarded; a write from
 * any other task is dropped (and still reported as accepted). */
void duneos_shellpipe_set_sink(duneos_shell_sink_fn sink, void *ctx);

/* SHELL-SPAWN-01: a write from a task that is not the sink's owner goes to this
 * router, which relays it when `task` is a foreground child and ignores it
 * otherwise. It may block the writer (a full relay with a live reader); it is
 * called with no lock held. Registered once by the supervisor. */
typedef void (*duneos_shellpipe_child_fn)(void *task, const char *data, size_t len);
void duneos_shellpipe_set_child_router(duneos_shellpipe_child_fn fn);

/* LINUX-01: a write to an fd that ioctl(fd, DUNEOS_SHELLPIPE_IOC_STDERR) marked
 * goes to this router instead of the stdout one: the supervisor's relay of a
 * foreground child's fd 2, drained apart from its fd 1. */
void duneos_shellpipe_set_err_router(duneos_shellpipe_child_fn fn);

/* A read of /dev/shellpipe by a streaming pipeline's stage: the supervisor's
 * answer for that task (bytes, 0 at end of stream, -errno), blocking until there
 * is one. A task that is not a stage reads end of stream. */
typedef ssize_t (*duneos_shellpipe_child_read_fn)(void *task, void *buf, size_t len);
void duneos_shellpipe_set_child_reader(duneos_shellpipe_child_read_fn fn);

/* ioctl(fd, DUNEOS_SHELLPIPE_IOC_PROBE) returns 0 on an fd open on /dev/shellpipe
 * and -1 on anything else: how the loader checks fd 1 is still its binding. */
#define DUNEOS_SHELLPIPE_IOC_PROBE 0x5350

/* Marks the fd it is called on as a standard-error sink (see
 * duneos_shellpipe_set_err_router): 0, or -1 with errno on anything else. */
#define DUNEOS_SHELLPIPE_IOC_STDERR 0x5351
