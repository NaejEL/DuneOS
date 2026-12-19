/*
 * nfc_ndef — see <duneos/nfc_ndef.h>.
 *
 * References: NFC Forum NDEF 1.0, Type 2 Tag 1.0 (TLV), URI RTD 1.0 (prefix
 * table), Text RTD 1.0, Wi-Fi Alliance Simple Configuration (attribute ids).
 */

#include "duneos/nfc_ndef.h"

#include <errno.h>
#include <string.h>

#define TLV_NULL        0x00
#define TLV_NDEF        0x03
#define TLV_TERMINATOR  0xFE

#define MB 0x80
#define ME 0x40
#define CF 0x20
#define SR 0x10
#define IL 0x08

#define TNF_WELL_KNOWN 0x01
#define TNF_MIME       0x02

#define WSC_MIME       "application/vnd.wfa.wsc"
#define WSC_CREDENTIAL 0x100E
#define WSC_SSID       0x1045
#define WSC_AUTH_TYPE  0x1003
#define WSC_NET_KEY    0x1027

static const char *const URI_PREFIX[] = {
    "", "http://www.", "https://www.", "http://", "https://", "tel:", "mailto:",
    "ftp://anonymous:anonymous@", "ftp://ftp.", "ftps://", "sftp://", "smb://",
    "nfs://", "ftp://", "dav://", "news:", "telnet://", "imap:", "rtsp://",
    "urn:", "pop:", "sip:", "sips:", "tftp:", "btspp://", "btl2cap://",
    "btgoep://", "tcpobex://", "irdaobex://", "file://", "urn:epc:id:",
    "urn:epc:tag:", "urn:epc:pat:", "urn:epc:raw:", "urn:epc:", "urn:nfc:",
};
#define URI_PREFIX_COUNT (sizeof(URI_PREFIX) / sizeof(URI_PREFIX[0]))

int nfc_ndef_find(const uint8_t *mem, size_t len, size_t *off, size_t *msg_len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t t = mem[i++];
        if (t == TLV_NULL) continue;
        if (t == TLV_TERMINATOR) return 0;
        if (i >= len) return -EBADMSG;
        size_t l = mem[i++];
        if (l == 0xFF) {
            if (i + 2 > len) return -EBADMSG;
            l = (size_t)(mem[i] << 8 | mem[i + 1]);
            i += 2;
        }
        if (l > len - i) return -EBADMSG;
        if (t == TLV_NDEF) {
            *off = i;
            *msg_len = l;
            return 1;
        }
        i += l;
    }
    return 0;
}

static void copy_text(char *dst, size_t cap, const uint8_t *src, size_t n)
{
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static const char *auth_name(uint16_t a)
{
    switch (a) {
    case 0x0001: return "Open";
    case 0x0002: return "WPA-PSK";
    case 0x0004: return "Shared";
    case 0x0008: return "WPA-EAP";
    case 0x0010: return "WPA2-EAP";
    case 0x0020: return "WPA2-PSK";
    case 0x0022: return "WPA/WPA2-PSK";
    default:     return "Unknown";
    }
}

/* WSC attributes: id(2) len(2) value. The credential nests the others. */
static void wsc_walk(const uint8_t *p, size_t n, nfc_ndef_rec_t *r, int depth)
{
    size_t i = 0;
    while (i + 4 <= n) {
        uint16_t id = be16(p + i), l = be16(p + i + 2);
        i += 4;
        if (l > n - i) return;
        if (id == WSC_CREDENTIAL && depth < 2) {
            wsc_walk(p + i, l, r, depth + 1);
        } else if (id == WSC_SSID) {
            copy_text(r->ssid, sizeof(r->ssid), p + i, l);
        } else if (id == WSC_AUTH_TYPE && l == 2) {
            strcpy(r->auth, auth_name(be16(p + i)));
        } else if (id == WSC_NET_KEY) {
            copy_text(r->net_key, sizeof(r->net_key), p + i, l);
        }
        i += l;
    }
}

static void fill_record(nfc_ndef_rec_t *r, uint8_t tnf, const uint8_t *type,
                        size_t tl, const uint8_t *pl, size_t pn)
{
    memset(r, 0, sizeof(*r));
    r->payload_len = (uint32_t)pn;
    copy_text(r->type, sizeof(r->type), type, tl);

    if (tnf == TNF_WELL_KNOWN && tl == 1 && type[0] == 'U' && pn >= 1) {
        const char *pre = pl[0] < URI_PREFIX_COUNT ? URI_PREFIX[pl[0]] : "";
        size_t cap = sizeof(r->text) - 1;
        size_t pre_n = strlen(pre);
        if (pre_n > cap) pre_n = cap;
        size_t take = pn - 1;
        if (take > cap - pre_n) take = cap - pre_n;
        r->kind = NFC_NDEF_URI;
        memcpy(r->text, pre, pre_n);
        memcpy(r->text + pre_n, pl + 1, take);
        r->text[pre_n + take] = '\0';
        return;
    }
    if (tnf == TNF_WELL_KNOWN && tl == 1 && type[0] == 'T' && pn >= 1) {
        size_t ll = pl[0] & 0x3F;
        if (ll + 1 > pn) return;
        r->kind = NFC_NDEF_TEXT;
        copy_text(r->lang, sizeof(r->lang), pl + 1, ll);
        if (pl[0] & 0x80) {
            strcpy(r->text, "(UTF-16 text)");
        } else {
            copy_text(r->text, sizeof(r->text), pl + 1 + ll, pn - 1 - ll);
        }
        return;
    }
    if (tnf == TNF_MIME && tl == sizeof(WSC_MIME) - 1 && memcmp(type, WSC_MIME, tl) == 0) {
        r->kind = NFC_NDEF_WIFI;
        wsc_walk(pl, pn, r, 0);
    }
}

int nfc_ndef_parse(const uint8_t *msg, size_t len, nfc_ndef_rec_t *recs, size_t max)
{
    size_t i = 0, count = 0;
    while (i < len) {
        uint8_t h = msg[i++];
        if (h & CF) return -ENOTSUP;
        if (i >= len) return -EBADMSG;
        size_t tl = msg[i++];
        size_t pn;
        if (h & SR) {
            if (i >= len) return -EBADMSG;
            pn = msg[i++];
        } else {
            if (len - i < 4) return -EBADMSG;
            uint32_t v = (uint32_t)msg[i] << 24 | (uint32_t)msg[i + 1] << 16
                       | (uint32_t)msg[i + 2] << 8 | msg[i + 3];
            i += 4;
            if (v > len) return -EBADMSG;
            pn = v;
        }
        size_t il = 0;
        if (h & IL) {
            if (i >= len) return -EBADMSG;
            il = msg[i++];
        }
        if (tl > len - i) return -EBADMSG;
        const uint8_t *type = msg + i;
        i += tl;
        if (il > len - i) return -EBADMSG;
        i += il;
        if (pn > len - i) return -EBADMSG;
        if (recs && count < max) fill_record(&recs[count], h & 0x07, type, tl, msg + i, pn);
        count++;
        i += pn;
        if (h & ME) break;
    }
    return (int)(recs && count > max ? max : count);
}

int nfc_ndef_from_dev(const nfc_dev_t *d, nfc_ndef_rec_t *recs, size_t max)
{
    if (!d || !nfc_type_is_ul(d->type) || d->u.ul.pages_read <= 4) return 0;
    const uint8_t *mem = d->u.ul.data + 16;
    size_t len = (size_t)(d->u.ul.pages_read - 4) * 4;
    size_t off, n;
    int rc = nfc_ndef_find(mem, len, &off, &n);
    if (rc <= 0) return rc;
    return nfc_ndef_parse(mem + off, n, recs, max);
}
