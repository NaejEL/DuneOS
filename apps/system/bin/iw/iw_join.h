#pragma once

/*
 * iw join's argument rules, free of libdune so the host suite runs them as shipped
 * (tests/host/test_iw_join.c): the saved join (`join <ssid> [psk]`) and the
 * temporary one (`join --temp <ssid>`), which takes no password and never touches
 * the saved-network file.
 */

#include <stdbool.h>

#define IW_SSID_MAX 32

typedef struct {
    bool        temp;
    const char *ssid;
    const char *psk;   /* NULL unless a saved join carried one */
    char        cmd[48];   /* the line sent to wifi_daemon */
} iw_join_t;

#define IW_JOIN_OK       0
#define IW_JOIN_TOO_LONG 1
#define IW_JOIN_USAGE    2

/* argv[0] is "iw", argv[1] is "join". */
int iw_join_parse(int argc, char *const argv[], iw_join_t *out);
