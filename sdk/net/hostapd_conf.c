#include "duneos/hostapd_conf.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "duneos/confline.h"
#include "duneos/errname.h"
#include "duneos/wifi.h"

#define LINE_MAX_BYTES 192

#define CIPHER_TKIP    1u
#define CIPHER_CCMP    2u
#define CIPHER_GCMP    4u
#define CIPHER_GCMP256 8u

#define KM_PSK 1u
#define KM_SAE 2u

typedef struct {
    bool has;
    int  line;
    char val[LINE_MAX_BYTES];
} raw_t;

typedef struct {
    raw_t interface, ssid, channel, hw_mode, wpa, pass, key_mgmt, wpa_pw, rsn_pw, w;
} raw_file_t;

static int bad_value(char *err, size_t n, const char *key, int line)
{
    snprintf(err, n, "hostapd: invalid value for '%s' (line %d)", key, line);
    return -EINVAL;
}

static raw_t *slot_of(raw_file_t *f, const char *key)
{
    static const struct { const char *name; size_t off; } map[] = {
        { "interface", offsetof(raw_file_t, interface) },
        { "ssid", offsetof(raw_file_t, ssid) },
        { "channel", offsetof(raw_file_t, channel) },
        { "hw_mode", offsetof(raw_file_t, hw_mode) },
        { "wpa", offsetof(raw_file_t, wpa) },
        { "wpa_passphrase", offsetof(raw_file_t, pass) },
        { "wpa_key_mgmt", offsetof(raw_file_t, key_mgmt) },
        { "wpa_pairwise", offsetof(raw_file_t, wpa_pw) },
        { "rsn_pairwise", offsetof(raw_file_t, rsn_pw) },
        { "ieee80211w", offsetof(raw_file_t, w) },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strcmp(map[i].name, key) == 0) return (raw_t *)((char *)f + map[i].off);
    }
    return NULL;
}

static bool parse_small(const char *s, int *out)
{
    if (*s == '\0') return false;
    int v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10 + (*s - '0');
        if (v > 9999) return false;
    }
    *out = v;
    return true;
}

static bool next_token(const char **p, char *tok, size_t cap)
{
    while (**p == ' ') (*p)++;
    if (**p == '\0') return false;
    size_t n = 0;
    while (**p != ' ' && **p != '\0') {
        if (n + 1 < cap) tok[n++] = **p;
        (*p)++;
    }
    tok[n] = '\0';
    return true;
}

static bool parse_pairwise(const char *v, unsigned *mask)
{
    char tok[16];
    unsigned m = 0;
    while (next_token(&v, tok, sizeof(tok))) {
        if (strcmp(tok, "TKIP") == 0) m |= CIPHER_TKIP;
        else if (strcmp(tok, "CCMP") == 0) m |= CIPHER_CCMP;
        else if (strcmp(tok, "GCMP") == 0) m |= CIPHER_GCMP;
        else if (strcmp(tok, "GCMP-256") == 0) m |= CIPHER_GCMP256;
        else return false;
    }
    if (m != CIPHER_TKIP && m != CIPHER_CCMP && m != (CIPHER_TKIP | CIPHER_CCMP) &&
        m != CIPHER_GCMP && m != CIPHER_GCMP256) {
        return false;
    }
    *mask = m;
    return true;
}

static bool parse_key_mgmt(const char *v, unsigned *mask)
{
    char tok[16];
    unsigned m = 0;
    while (next_token(&v, tok, sizeof(tok))) {
        if (strcmp(tok, "WPA-PSK") == 0) m |= KM_PSK;
        else if (strcmp(tok, "SAE") == 0) m |= KM_SAE;
        else return false;
    }
    if (m == 0) return false;
    *mask = m;
    return true;
}

static const char *cipher_name(unsigned m)
{
    switch (m) {
    case CIPHER_TKIP: return "TKIP";
    case CIPHER_CCMP: return "CCMP";
    case CIPHER_TKIP | CIPHER_CCMP: return "TKIP CCMP";
    case CIPHER_GCMP: return "GCMP";
    default: return "GCMP-256";
    }
}

static unsigned cipher_flag(unsigned m)
{
    switch (m) {
    case CIPHER_TKIP: return DUNEOS_WIFI_AP_CIPHER_TKIP;
    case CIPHER_CCMP: return DUNEOS_WIFI_AP_CIPHER_CCMP;
    case CIPHER_TKIP | CIPHER_CCMP: return DUNEOS_WIFI_AP_CIPHER_TKIP_CCMP;
    case CIPHER_GCMP: return DUNEOS_WIFI_AP_CIPHER_GCMP;
    default: return DUNEOS_WIFI_AP_CIPHER_GCMP256;
    }
}

static uint32_t fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static int read_file(const char *text, raw_file_t *f, char *err, size_t errsz)
{
    char line[LINE_MAX_BYTES];
    int n = 0;
    for (;;) {
        int rc = conf_next_line(&text, line, sizeof(line));
        if (rc == 0) break;
        n++;
        if (rc < 0) {
            snprintf(err, errsz, "hostapd: line %d is too long", n);
            conf_wipe(line, sizeof(line));
            return -EINVAL;
        }
        const char *p = conf_skip_space(line);
        if (*p == '#' || *p == '\0') continue;

        char *eq = strchr(line, '=');
        if (!eq) {
            snprintf(err, errsz, "hostapd: invalid line (line %d)", n);
            conf_wipe(line, sizeof(line));
            return -EINVAL;
        }
        *eq = '\0';
        const char *key = conf_skip_space(line);
        raw_t *slot = slot_of(f, key);
        if (!slot) {
            snprintf(err, errsz, "hostapd: unsupported key '%s' (line %d)", key, n);
            conf_wipe(line, sizeof(line));
            return -EINVAL;
        }
        slot->has = true;
        slot->line = n;
        snprintf(slot->val, sizeof(slot->val), "%s", eq + 1);
    }
    conf_wipe(line, sizeof(line));
    return 0;
}

int hostapd_conf_parse(const char *text, hostapd_conf_t *out, char *err, size_t errsz)
{
    raw_file_t f;
    memset(&f, 0, sizeof(f));
    memset(out, 0, sizeof(*out));
    err[0] = '\0';

    int rc = read_file(text, &f, err, errsz);
    if (rc != 0) {
        conf_wipe(&f, sizeof(f));
        return rc;
    }

    int ch = 1, wpa = 0, w = 0;
    unsigned wpa_pw = CIPHER_TKIP, rsn_pw = CIPHER_TKIP, km = KM_PSK, cipher = 0, pmf = 0;

    if (f.interface.has && strcmp(f.interface.val, "ap0") != 0) {
        snprintf(err, errsz, "hostapd: invalid value for 'interface' (line %d): the AP interface is ap0",
                 f.interface.line);
        rc = -EINVAL;
    } else if (!f.ssid.has || f.ssid.val[0] == '\0' || strlen(f.ssid.val) > 32) {
        rc = bad_value(err, errsz, "ssid", f.ssid.has ? f.ssid.line : 0);
    } else if (f.channel.has && (!parse_small(f.channel.val, &ch) || ch < 1 || ch > 13)) {
        rc = bad_value(err, errsz, "channel", f.channel.line);
    } else if (f.hw_mode.has && strcmp(f.hw_mode.val, "g") != 0) {
        rc = bad_value(err, errsz, "hw_mode", f.hw_mode.line);
    } else if (f.wpa.has && (!parse_small(f.wpa.val, &wpa) || wpa > 3)) {
        rc = bad_value(err, errsz, "wpa", f.wpa.line);
    } else if (f.key_mgmt.has && !parse_key_mgmt(f.key_mgmt.val, &km)) {
        rc = bad_value(err, errsz, "wpa_key_mgmt", f.key_mgmt.line);
    } else if (f.wpa_pw.has && !parse_pairwise(f.wpa_pw.val, &wpa_pw)) {
        rc = bad_value(err, errsz, "wpa_pairwise", f.wpa_pw.line);
    } else if (f.rsn_pw.has && !parse_pairwise(f.rsn_pw.val, &rsn_pw)) {
        rc = bad_value(err, errsz, "rsn_pairwise", f.rsn_pw.line);
    } else if (f.w.has && (!parse_small(f.w.val, &w) || (w != 1 && w != 2))) {
        rc = bad_value(err, errsz, "ieee80211w", f.w.line);
    }

    const bool sae = (km & KM_SAE) != 0;
    const bool psk = (km & KM_PSK) != 0;

    if (rc == 0 && wpa != 0) {
        size_t pl = strlen(f.pass.val);
        if (!f.pass.has || pl < 8 || pl > 63) {
            rc = bad_value(err, errsz, "wpa_passphrase", f.pass.has ? f.pass.line : 0);
        }
    }

    if (rc == 0 && wpa != 0) {
        if (!f.rsn_pw.has && f.wpa_pw.has) rsn_pw = wpa_pw;
        if (sae && !f.wpa_pw.has && !f.rsn_pw.has) wpa_pw = rsn_pw = CIPHER_CCMP;
        cipher = wpa == 1 ? wpa_pw : rsn_pw;
        const int cipher_line = f.rsn_pw.has ? f.rsn_pw.line : f.wpa_pw.line;

        if (sae && wpa != 2) {
            rc = bad_value(err, errsz, "wpa_key_mgmt", f.key_mgmt.line);
        } else if (wpa == 3 && wpa_pw != rsn_pw) {
            rc = bad_value(err, errsz, "rsn_pairwise", cipher_line);
        } else if (sae && (cipher & CIPHER_TKIP)) {
            rc = bad_value(err, errsz, "rsn_pairwise", cipher_line);
        } else if ((cipher & (CIPHER_GCMP | CIPHER_GCMP256)) && wpa != 2) {
            rc = bad_value(err, errsz, wpa == 1 ? "wpa_pairwise" : "rsn_pairwise", cipher_line);
        } else if (f.w.has && wpa != 2) {
            rc = bad_value(err, errsz, "ieee80211w", f.w.line);
        } else if (sae && !psk && f.w.has && w == 1) {
            rc = bad_value(err, errsz, "ieee80211w", f.w.line);
        } else if (sae && psk && f.w.has && w == 2) {
            rc = bad_value(err, errsz, "ieee80211w", f.w.line);
        } else if (sae && !psk) {
            pmf = DUNEOS_WIFI_AP_PMF_REQUIRED;
        } else if (sae) {
            pmf = DUNEOS_WIFI_AP_PMF_CAPABLE;
        } else if (f.w.has) {
            pmf = w == 2 ? DUNEOS_WIFI_AP_PMF_REQUIRED : DUNEOS_WIFI_AP_PMF_CAPABLE;
        }
    }
    if (rc != 0) {
        conf_wipe(&f, sizeof(f));
        return rc;
    }

    memcpy(out->ssid, f.ssid.val, strlen(f.ssid.val) + 1);
    out->channel = (uint8_t)ch;
    out->wpa = (uint8_t)wpa;
    out->open = wpa == 0;
    snprintf(out->radio_key, sizeof(out->radio_key), "interface");
    if (out->open) {
        out->flags = DUNEOS_WIFI_AP_OPEN;
        snprintf(out->key_mgmt, sizeof(out->key_mgmt), "NONE");
    } else {
        memcpy(out->psk, f.pass.val, strlen(f.pass.val) + 1);
        out->psk_hash = fnv1a(out->psk);
        unsigned kmf;
        if (wpa == 1) kmf = DUNEOS_WIFI_AP_KM_WPA;
        else if (wpa == 3) kmf = DUNEOS_WIFI_AP_KM_WPA_WPA2;
        else if (sae && psk) kmf = DUNEOS_WIFI_AP_KM_WPA2_SAE;
        else if (sae) kmf = DUNEOS_WIFI_AP_KM_SAE;
        else kmf = DUNEOS_WIFI_AP_KM_WPA2;
        out->flags = kmf | cipher_flag(cipher) | pmf;
        snprintf(out->key_mgmt, sizeof(out->key_mgmt), "%s", sae && psk ? "WPA-PSK SAE" : sae ? "SAE" : "WPA-PSK");
        snprintf(out->pairwise, sizeof(out->pairwise), "%s", cipher_name(cipher));
        if (cipher & (CIPHER_GCMP | CIPHER_GCMP256)) {
            snprintf(out->radio_key, sizeof(out->radio_key), "%s", wpa == 1 ? "wpa_pairwise" : "rsn_pairwise");
        } else if (sae) {
            snprintf(out->radio_key, sizeof(out->radio_key), "wpa_key_mgmt");
        }
    }
    conf_wipe(&f, sizeof(f));
    return 0;
}

bool hostapd_conf_same(const hostapd_conf_t *a, const hostapd_conf_t *b)
{
    return strcmp(a->ssid, b->ssid) == 0 && a->channel == b->channel && a->flags == b->flags &&
           a->psk_hash == b->psk_hash;
}

int hostapd_state_format(const hostapd_state_t *st, char *buf, size_t cap)
{
    int n = snprintf(buf, cap,
                     "state=%s\nerror=%s\ndetail=%s\nssid=%s\nchannel=%d\nwpa=%d\nkey_mgmt=%s\n"
                     "pairwise=%s\nnum_sta=%d\naddress=%s\nowner=%d\nseq=%u\n",
                     st->enabled ? "ENABLED" : "DISABLED", st->err ? net_errname(st->err) : "none",
                     st->detail, st->ssid, st->channel, st->wpa, st->key_mgmt, st->pairwise,
                     st->num_sta, st->address, st->owner, st->seq);
    if (n < 0 || (size_t)n >= cap) return -E2BIG;
    return n;
}

int hostapd_state_get(const char *text, const char *key, char *out, size_t outsz)
{
    size_t kl = strlen(key);
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len > kl && strncmp(p, key, kl) == 0 && p[kl] == '=') {
            size_t vl = len - kl - 1;
            if (vl >= outsz) vl = outsz - 1;
            memcpy(out, p + kl + 1, vl);
            out[vl] = '\0';
            return 0;
        }
        p += len + (e ? 1 : 0);
    }
    return -ENOENT;
}
