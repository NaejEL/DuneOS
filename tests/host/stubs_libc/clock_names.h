#pragma once
/* Included before clock.c. The PC's headers come first, so that their "never NULL" stays on the PC's own functions and
 * the ones under test keep their checks. */
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#define clock_gettime dune_gettime
#define clock_settime dune_settime
#define clock_getres  dune_getres
#define gettimeofday  dune_gettimeofday
#define settimeofday  dune_settimeofday
#define usleep        dune_usleep
#define sleep         dune_sleep
