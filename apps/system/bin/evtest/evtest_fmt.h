#pragma once

/*
 * evtest's lines, as pure functions of an event and a topology, so the host suite runs
 * the shipped code (tests/host/test_evtest_fmt.c). The codes are DuneOS's values under
 * Linux's names until the key codes follow Linux.
 */

#if !defined(DUNEOS_HAVE_TOUCH) && defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#  endif
#endif

#include <stddef.h>

#include <duneos/input_ioctl.h>

#define EVTEST_USAGE "usage: evtest [DEVICE]"

/* "Event: time S.UUUUUU, type 1 (EV_KEY), code 13 (KEY_ENTER), value 1". Returns the
 * length written (no newline), or -1 when it does not fit. */
int evtest_fmt_event(const input_event_t *ev, char *buf, size_t n);

#ifdef DUNEOS_HAVE_TOUCH
#define EVTEST_HEADER_LINES 7
#else
#define EVTEST_HEADER_LINES 6
#endif

/* Line `idx` (0 .. EVTEST_HEADER_LINES - 1) of the header: driver version, device name,
 * the supported event types the topology reports, then the "Testing ..." line. 0 when the
 * line does not apply to this device (an event type it lacks); -1 when it does not fit. */
int evtest_fmt_header(unsigned idx, const char *device, const input_topology_t *topo,
                      char *buf, size_t n);
