#pragma once
/*
 * Standard header name for an app (POSIX-06). The declarations and constants are
 * <duneos/socket.h>'s, which stays the single copy. This directory is on the app
 * include path only: dbt adds it to an app build, never to the kernel's, whose
 * ESP-IDF lwIP has headers of the same names.
 */
#include <duneos/socket.h>
