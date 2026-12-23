#include "wpa_cli_cli.h"

#include <stdio.h>
#include <string.h>

#define T_FAST   5000
#define T_SCAN   20000
#define T_JOIN   40000

static const struct { const char *name; const char *verb; int min_args; int max_args; int ms; } k_cmds[] = {
    { "ping",            "PING",            0, 0, T_FAST },
    { "status",          "STATUS",          0, 0, T_FAST },
    { "scan",            "SCAN",            0, 0, T_SCAN },
    { "scan_results",    "SCAN_RESULTS",    0, 0, T_SCAN },
    { "list_networks",   "LIST_NETWORKS",   0, 0, T_FAST },
    { "add_network",     "ADD_NETWORK",     0, 0, T_FAST },
    { "set_network",     "SET_NETWORK",     3, 8, T_FAST },
    { "get_network",     "GET_NETWORK",     2, 2, T_FAST },
    { "select_network",  "SELECT_NETWORK",  1, 1, T_JOIN },
    { "enable_network",  "ENABLE_NETWORK",  1, 1, T_FAST },
    { "disable_network", "DISABLE_NETWORK", 1, 1, T_FAST },
    { "remove_network",  "REMOVE_NETWORK",  1, 1, T_FAST },
    { "save_config",     "SAVE_CONFIG",     0, 0, T_FAST },
    { "disconnect",      "DISCONNECT",      0, 0, T_FAST },
    { "reconnect",       "RECONNECT",       0, 0, T_FAST },
};

static int id_ok(const char *s)
{
    if (!*s) return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9') return 0;
    return 1;
}

static int append(char *line, size_t cap, size_t *o, const char *s)
{
    size_t n = strlen(s);
    if (*o + n + 1 >= cap) return -1;
    memcpy(line + *o, s, n);
    *o += n;
    line[*o] = '\0';
    return 0;
}

void wpa_parse(int argc, char **argv, wpa_cmd_t *c)
{
    memset(c, 0, sizeof *c);
    c->kind = WPA_BAD_USAGE;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-i") == 0) {
        if (i + 1 >= argc) return;
        if (strcmp(argv[i + 1], WPA_IFNAME) != 0) {
            c->kind = WPA_BAD_IFACE;
            c->word = argv[i + 1];
            return;
        }
        i += 2;
    }
    if (i >= argc) return;

    for (size_t k = 0; k < sizeof k_cmds / sizeof k_cmds[0]; k++) {
        if (strcmp(argv[i], k_cmds[k].name) != 0) continue;
        int args = argc - i - 1;
        if (args < k_cmds[k].min_args || args > k_cmds[k].max_args) return;
        if (k_cmds[k].min_args >= 1 && !id_ok(argv[i + 1])) return;

        size_t o = 0;
        if (append(c->line, sizeof c->line, &o, k_cmds[k].verb) != 0) return;
        for (int a = 1; a <= args; a++) {
            if (append(c->line, sizeof c->line, &o, " ") != 0 ||
                append(c->line, sizeof c->line, &o, argv[i + a]) != 0) {
                c->line[0] = '\0';
                return;
            }
        }
        c->timeout_ms = k_cmds[k].ms;
        c->kind = WPA_OK;
        return;
    }
    c->kind = WPA_BAD_COMMAND;
    c->word = argv[i];
}

int wpa_reply_failed(const char *reply)
{
    return strncmp(reply, "FAIL", 4) == 0;
}
