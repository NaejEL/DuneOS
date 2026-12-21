#include "iw_join.h"

#include <stdio.h>
#include <string.h>

int iw_join_parse(int argc, char *const argv[], iw_join_t *out)
{
    memset(out, 0, sizeof(*out));
    if (argc < 3) return IW_JOIN_USAGE;

    int at = 2;
    if (strcmp(argv[2], "--temp") == 0) {
        out->temp = true;
        at = 3;
        if (argc != 4) return IW_JOIN_USAGE;
    } else if (argc > 4) {
        return IW_JOIN_USAGE;
    }

    out->ssid = argv[at];
    if (!out->temp && argc > at + 1) out->psk = argv[at + 1];
    if (strlen(out->ssid) > IW_SSID_MAX) return IW_JOIN_TOO_LONG;

    snprintf(out->cmd, sizeof(out->cmd), "%s %s", out->temp ? "JOINTEMP" : "JOIN", out->ssid);
    return IW_JOIN_OK;
}
