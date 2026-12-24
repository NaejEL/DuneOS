#include "iw_cli.h"

#include <stdio.h>
#include <string.h>

static const struct { const char *verb, *moved; } k_moved[] = {
    { "scan",      "iw dev " IW_IFNAME " scan" },
    { "status",    "iw dev " IW_IFNAME " link, or: wpa_cli status" },
    { "join",      "wpa_cli add_network / set_network / select_network, or: iw dev " IW_IFNAME " connect SSID" },
    { "reconnect", "wpa_cli reconnect" },
};

int iw_moved_message(const iw_cmd_t *c, char *out, size_t cap)
{
    snprintf(out, cap, "'%s' moved to: %s", c->verb, c->moved);
    return IW_EXIT_FAIL;
}

int iw_ssid_ok(const char *ssid)
{
    size_t n = strlen(ssid);
    return n >= 1 && n <= 32;
}

void iw_parse(int argc, char **argv, iw_cmd_t *c)
{
    memset(c, 0, sizeof *c);
    c->kind = IW_BAD_USAGE;
    if (argc < 2) return;

    for (size_t i = 0; i < sizeof k_moved / sizeof k_moved[0]; i++) {
        if (strcmp(argv[1], k_moved[i].verb) == 0) {
            c->kind = IW_MOVED;
            c->verb = k_moved[i].verb;
            c->moved = k_moved[i].moved;
            return;
        }
    }
    if (strcmp(argv[1], "disconnect") == 0) {
        c->kind = IW_MOVED;
        c->verb = "disconnect";
        c->moved = "iw dev " IW_IFNAME " disconnect";
        return;
    }
    if (strcmp(argv[1], "dev") != 0) return;
    if (argc == 2) { c->kind = IW_DEV; return; }
    if (strcmp(argv[2], IW_IFNAME) != 0) { c->kind = IW_BAD_IFACE; c->verb = argv[2]; return; }
    if (argc < 4) return;

    const char *verb = argv[3];
    if (strcmp(verb, "scan") == 0 && argc == 4)            c->kind = IW_SCAN;
    else if (strcmp(verb, "scan") == 0 && argc == 5 && strcmp(argv[4], "passive") == 0)
        c->kind = IW_SCAN_PASSIVE;
    else if (strcmp(verb, "link") == 0 && argc == 4)       c->kind = IW_LINK;
    else if (strcmp(verb, "disconnect") == 0 && argc == 4) c->kind = IW_DISCONNECT;
    else if (strcmp(verb, "connect") == 0 && argc == 5) {
        c->kind = IW_CONNECT;
        c->ssid = argv[4];
    }
}

int iw_channel_mhz(int channel)
{
    if (channel >= 1 && channel <= 13) return 2407 + 5 * channel;
    if (channel == 14) return 2484;
    return 0;
}

int iw_fmt_dev(char lines[3][64])
{
    snprintf(lines[0], 64, "phy#0");
    snprintf(lines[1], 64, "\tInterface %s", IW_IFNAME);
    snprintf(lines[2], 64, "\t\ttype managed");
    return 3;
}

int iw_fmt_bss(const char *ssid, int rssi_dbm, int channel, int secured, char lines[5][96])
{
    snprintf(lines[0], 96, "BSS 00:00:00:00:00:00(on %s)", IW_IFNAME);
    snprintf(lines[1], 96, "\tfreq: %d", iw_channel_mhz(channel));
    snprintf(lines[2], 96, "\tsignal: %d.00 dBm", rssi_dbm);
    snprintf(lines[3], 96, "\tSSID: %s", ssid);
    snprintf(lines[4], 96, "\tcapability: %s", secured ? "ESS Privacy" : "ESS");
    return 5;
}

int iw_fmt_link(const char *ssid, int rssi_dbm, int channel, char lines[4][96])
{
    if (!ssid) {
        snprintf(lines[0], 96, "Not connected.");
        return 1;
    }
    snprintf(lines[0], 96, "Connected to 00:00:00:00:00:00 (on %s)", IW_IFNAME);
    int n = 1;
    snprintf(lines[n++], 96, "\tSSID: %s", ssid);
    if (iw_channel_mhz(channel) != 0) snprintf(lines[n++], 96, "\tfreq: %d", iw_channel_mhz(channel));
    snprintf(lines[n++], 96, "\tsignal: %d dBm", rssi_dbm);
    return n;
}
