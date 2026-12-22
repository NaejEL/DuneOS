/*
 * Board check for the soft-AP. Usage:
 *   ap_smoke <ssid> [--open] [--psk-file <path>] [--channel <n>]
 *
 * Starts the board's own WiFi network and serves one page (GET / answers
 * "DuneOS AP OK") through the SDK HTTP server. The passphrase comes from a file
 * (default /data/wifi/ap.psk, read by the SDK loader), never from the command
 * line. It prints the AP status, then one line per station that joins or
 * leaves, and runs until it is stopped; the kernel stops the AP when it ends.
 *
 * Exit codes: 0 stopped, 1 passphrase unreadable or the HTTP listener failed, 2 usage,
 * 3 the board's station address is inside 192.168.4.0/24 (the soft-AP's own network: a
 * station associated to another DuneOS access point holds one), 4 too little internal RAM,
 * 5 an access point is already up, 6 the interface is administratively down, 7 any other
 * refusal. Beside an associated station the soft-AP shares the station's channel; the
 * line "ap_smoke: AP up" prints the channel in use.
 *
 * ap_smoke owns the access point itself, so it and the hostapd daemon exclude each other:
 * started while hostapd's AP is up, ap_smoke gets -EBUSY (exit 5); started while ap_smoke's
 * AP is up, hostapd publishes error=EBUSY with the owner's pid and waits for a verb.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
extern int usleep(unsigned int usec);

#include <duneos/bin_args.h>
#include "duneos/httpd.h"
#include "duneos/psk_file.h"
#include "duneos/wifi.h"

extern void duneos_exit(int code);

#define DEFAULT_PSK_FILE  "/data/wifi/ap.psk"
#define HTTP_PORT         80
#define POLL_MS           200
#define STATION_SCAN_EVERY 3
#define MAX_ARGS          8

static const char PAGE[] = "<html><body><h1>DuneOS AP OK</h1></body></html>\n";

static httpd_t s_srv;

static void say(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
}

static void usage(void)
{
    say("usage: ap_smoke <ssid> [--open] [--psk-file <path>] [--channel <n>]\r\n"
        "exit: 0 stopped, 1 key or listener, 2 usage, 3 station address in 192.168.4.0/24,\r\n"
        "      4 too little RAM, 5 AP already up, 6 interface down, 7 other refusal\r\n");
}

static int start_failure(int err)
{
    switch (err) {
    case EADDRINUSE:
        say("ap_smoke: the station's address is inside 192.168.4.0/24, the soft-AP's network "
            "(error %d)\r\n", err);
        return 3;
    case ENOMEM:
        say("ap_smoke: too little internal RAM for the access point (error %d)\r\n", err);
        return 4;
    case EBUSY:
        say("ap_smoke: an access point is already up (error %d)\r\n", err);
        return 5;
    case ENETDOWN:
        say("ap_smoke: the interface is administratively down (error %d)\r\n", err);
        return 6;
    default:
        say("ap_smoke: cannot start the access point (error %d)\r\n", err);
        return 7;
    }
}

static void on_root(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req; (void)ctx;
    resp->status       = 200;
    resp->content_type = "text/html";
    resp->body         = PAGE;
    resp->body_len     = sizeof(PAGE) - 1;
}

static int parse_channel(const char *s)
{
    int v = 0;
    if (*s == '\0') return -1;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > 99) return -1;
    }
    return v;
}

typedef struct {
    uint8_t mac[6];
    char    ip[16];
    uint8_t seen;
    uint8_t announced;
} station_t;

static station_t s_known[DUNEOS_WIFI_AP_MAX_STATIONS];

static void format_mac(const uint8_t *m, char *out, size_t n)
{
    snprintf(out, n, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static void report_stations(void)
{
    duneos_wifi_ap_client_t now[DUNEOS_WIFI_AP_MAX_STATIONS];
    int n = duneos_wifi_ap_clients(now, DUNEOS_WIFI_AP_MAX_STATIONS);
    if (n < 0) return;

    for (int k = 0; k < DUNEOS_WIFI_AP_MAX_STATIONS; k++) s_known[k].seen = 0;

    for (int i = 0; i < n; i++) {
        int slot = -1;
        for (int k = 0; k < DUNEOS_WIFI_AP_MAX_STATIONS; k++) {
            if (s_known[k].announced && memcmp(s_known[k].mac, now[i].mac, 6) == 0) { slot = k; break; }
        }
        if (slot < 0) {
            if (now[i].ip[0] == '\0') continue;
            for (int k = 0; k < DUNEOS_WIFI_AP_MAX_STATIONS; k++) {
                if (!s_known[k].announced) { slot = k; break; }
            }
            if (slot < 0) continue;
            memcpy(s_known[slot].mac, now[i].mac, 6);
            snprintf(s_known[slot].ip, sizeof(s_known[slot].ip), "%s", now[i].ip);
            s_known[slot].announced = 1;
            char mac[18];
            format_mac(now[i].mac, mac, sizeof(mac));
            say("ap_smoke: join %s %s\r\n", mac, now[i].ip);
        }
        s_known[slot].seen = 1;
    }

    for (int k = 0; k < DUNEOS_WIFI_AP_MAX_STATIONS; k++) {
        if (s_known[k].announced && !s_known[k].seen) {
            char mac[18];
            format_mac(s_known[k].mac, mac, sizeof(mac));
            say("ap_smoke: leave %s %s\r\n", mac, s_known[k].ip);
            s_known[k].announced = 0;
        }
    }
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAX_ARGS];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, MAX_ARGS);
    (void)cwd;

    const char *ssid = NULL;
    const char *psk_path = DEFAULT_PSK_FILE;
    int channel = 0;
    bool open_net = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--open") == 0) {
            open_net = true;
        } else if (strcmp(argv[i], "--psk-file") == 0 && i + 1 < argc) {
            psk_path = argv[++i];
        } else if (strcmp(argv[i], "--channel") == 0 && i + 1 < argc) {
            channel = parse_channel(argv[++i]);
            if (channel < 0) {
                usage();
                duneos_exit(2);
                return;
            }
        } else if (argv[i][0] != '-' && !ssid) {
            ssid = argv[i];
        } else {
            usage();
            duneos_exit(2);
            return;
        }
    }
    if (!ssid) {
        usage();
        duneos_exit(2);
        return;
    }

    char psk[PSK_FILE_BUF_SIZE];
    psk[0] = '\0';
    if (!open_net) {
        int rc = psk_file_read(psk_path, psk, sizeof(psk));
        if (rc != 0) {
            say("ap_smoke: cannot read the passphrase from %s (error %d)\r\n", psk_path, -rc);
            duneos_exit(1);
            return;
        }
    }

    int rc = duneos_wifi_ap_start(ssid, open_net ? NULL : psk, channel,
                                  open_net ? DUNEOS_WIFI_AP_OPEN : 0);
    volatile char *w = psk;
    for (size_t i = 0; i < sizeof(psk); i++) w[i] = 0;
    if (rc < 0) {
        duneos_exit(start_failure(-rc));
        return;
    }

    duneos_wifi_ap_status_t st;
    memset(&st, 0, sizeof(st));
    if (duneos_wifi_ap_status(&st) == 0) {
        say("ap_smoke: AP up ssid=%s ch=%d ip=%s %s\r\n", st.ssid, st.channel, st.ip,
            st.open ? "open" : "WPA2");
        if (st.channel != (channel ? channel : 1))
            say("ap_smoke: channel %d is the station's, not the requested %d\r\n", st.channel,
                channel ? channel : 1);
    }

    httpd_init(&s_srv);
    httpd_route(&s_srv, "/", on_root, NULL);
    rc = httpd_listen(&s_srv, HTTP_PORT);
    if (rc < 0) {
        say("ap_smoke: cannot listen on :%d (error %d)\r\n", HTTP_PORT, -rc);
        duneos_wifi_ap_stop();
        duneos_exit(1);
        return;
    }
    say("ap_smoke: serving http://%s/\r\n", st.ip);

    unsigned tick = 0;
    for (;;) {
        rc = httpd_poll(&s_srv, POLL_MS);
        if (rc == -EINTR) break;
        if (rc < 0) usleep(POLL_MS * 1000);
        if (tick++ % STATION_SCAN_EVERY == 0) report_stations();
    }

    httpd_close(&s_srv);
    duneos_wifi_ap_stop();
    duneos_exit(0);
}
