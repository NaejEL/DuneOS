/*
 * test_nfc_probe — the headless probe of sdk/nfc/nfc_probe.c against a
 * frame-level fake PN532: the firmware line, the card line with the UID
 * length and never the UID, a silent chip, and a field with no card.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_probe.h"
#include "tassert.h"

#define MAX_QUEUE 6

typedef struct {
    int      silent;        /* the chip never answers */
    int      card;          /* a card is in the field */
    int      list_busy;     /* the list command stays outstanding */
    uint8_t  q[MAX_QUEUE][64];
    size_t   qlen[MAX_QUEUE];
    int      qn;
    int      aborts;
} chip_t;

static const uint8_t ACK_FRAME[] = { 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };

static void q_push(chip_t *c, const uint8_t *frame, size_t n)
{
    memcpy(c->q[c->qn] + 1, frame, n);
    c->q[c->qn][0] = 0x01;
    c->qlen[c->qn] = n + 1;
    c->qn++;
}

static void q_resp(chip_t *c, const uint8_t *pd, size_t n)
{
    uint8_t f[64];
    size_t k = 0;
    f[k++] = 0x00; f[k++] = 0x00; f[k++] = 0xFF;
    f[k++] = (uint8_t)(n + 1);
    f[k++] = (uint8_t)(0x100 - (n + 1));
    f[k++] = PN532_TFI_CHIP;
    uint8_t sum = PN532_TFI_CHIP;
    for (size_t i = 0; i < n; i++) { f[k++] = pd[i]; sum = (uint8_t)(sum + pd[i]); }
    f[k++] = (uint8_t)(0x100 - sum);
    f[k++] = 0x00;
    q_push(c, f, k);
}

static int chip_write(void *ctx, const uint8_t *buf, size_t len)
{
    chip_t *c = ctx;
    if (c->silent) return 0;
    if (len == sizeof(ACK_FRAME) && memcmp(buf, ACK_FRAME, len) == 0) {
        c->aborts++;
        c->qn = 0;
        return 0;
    }
    q_push(c, ACK_FRAME, 6);
    switch (buf[6]) {
    case 0x14: { const uint8_t pd[] = { 0x15 }; q_resp(c, pd, 1); break; }
    case 0x02: { const uint8_t pd[] = { 0x03, 0x32, 0x01, 0x06, 0x07 }; q_resp(c, pd, 5); break; }
    case 0x4A:
        if (c->list_busy) break;
        if (c->card) {
            const uint8_t pd[] = { 0x4B, 0x01, 0x01, 0x00, 0x04, 0x08, 0x04,
                                   0xDE, 0xAD, 0xBE, 0xEF };
            q_resp(c, pd, sizeof(pd));
        } else {
            const uint8_t pd[] = { 0x4B, 0x00 };
            q_resp(c, pd, 2);
        }
        break;
    case 0x52: { const uint8_t pd[] = { 0x53, 0x00 }; q_resp(c, pd, 2); break; }
    default:
        fprintf(stderr, "unexpected command %02X\n", buf[6]);
        exit(2);
    }
    return 0;
}

static int chip_read(void *ctx, uint8_t *buf, size_t len)
{
    chip_t *c = ctx;
    memset(buf, 0, len);
    if (c->qn == 0) return 0;
    if (len == 1) { buf[0] = 0x01; return 0; }
    size_t n = c->qlen[0] < len ? c->qlen[0] : len;
    memcpy(buf, c->q[0], n);
    memmove(c->q[0], c->q[1], (size_t)(MAX_QUEUE - 1) * sizeof(c->q[0]));
    memmove(&c->qlen[0], &c->qlen[1], (MAX_QUEUE - 1) * sizeof(c->qlen[0]));
    c->qn--;
    return 0;
}

static void chip_delay(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

typedef struct {
    char lines[4][NFC_PROBE_LINE_MAX];
    int  n;
} said_t;

static void say(void *ctx, const char *line)
{
    said_t *s = ctx;
    if (s->n < 4) snprintf(s->lines[s->n++], NFC_PROBE_LINE_MAX, "%s", line);
}

static chip_t s_chip;
static pn532_t s_nfc;

static int run(said_t *s)
{
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    memset(s, 0, sizeof(*s));
    return nfc_probe(&s_nfc, say, s);
}

static void test_card(void)
{
    said_t s;
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.card = 1;
    CHECK_INT(run(&s), 0);
    CHECK_INT(s.n, 2);
    CHECK_STR(s.lines[0], "PN532 IC 0x32 firmware 1.6 support 0x07");
    CHECK_STR(s.lines[1], "card: Mifare Classic uid_len 4");
    for (int i = 0; i < s.n; i++) {
        CHECK(strstr(s.lines[i], "DEAD") == NULL && strstr(s.lines[i], "dead") == NULL);
        CHECK(strstr(s.lines[i], "DE:AD") == NULL);
    }
}

static void test_no_card(void)
{
    said_t s;
    memset(&s_chip, 0, sizeof(s_chip));
    CHECK_INT(run(&s), 0);
    CHECK_INT(s.n, 1);
    CHECK_STR(s.lines[0], "PN532 IC 0x32 firmware 1.6 support 0x07");

    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.list_busy = 1;
    CHECK_INT(run(&s), 0);
    CHECK_INT(s.n, 1);
    CHECK(s_chip.aborts >= 1);
}

static void test_silent(void)
{
    said_t s;
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.silent = 1;
    int rc = run(&s);
    CHECK(rc < 0);
    CHECK_INT(s.n, 1);
    char want[NFC_PROBE_LINE_MAX];
    snprintf(want, sizeof(want), "PN532 no answer (%d)", rc);
    CHECK_STR(s.lines[0], want);
}

int main(void)
{
    test_card();
    test_no_card();
    test_silent();
    return t_report("test_nfc_probe");
}
