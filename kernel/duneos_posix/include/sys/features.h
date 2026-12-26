/* PicoLibc's feature macros, plus the POSIX options this layer implements (pthread, clocks). */
#include_next <sys/features.h>

#ifndef _POSIX_THREADS
#define _POSIX_THREADS                  1
#define _POSIX_TIMEOUTS                 1
#define _POSIX_TIMERS                   1
#define _POSIX_MONOTONIC_CLOCK          200112L
#define _POSIX_CLOCK_SELECTION          200112L
#define _UNIX98_THREAD_MUTEX_ATTRIBUTES 1
#define _POSIX_READER_WRITER_LOCKS      200112L
#endif
