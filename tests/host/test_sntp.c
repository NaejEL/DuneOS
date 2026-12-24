/*
 * SETTINGS-06 AC5 — the SNTPv4 packet and schedule logic, compiled from the
 * shipped apps/system/ntpd/sntp.c with only its pure half (-DSNTP_PURE_ONLY).
 */

#include <stdint.h>
#include <string.h>

#include "sntp.h"
#include "tassert.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static void good_reply(uint8_t rsp[SNTP_PACKET_LEN], const uint8_t req[SNTP_PACKET_LEN],
                       uint32_t sec, uint32_t frac)
{
    memset(rsp, 0, SNTP_PACKET_LEN);
    rsp[0] = 0x24;
    rsp[1] = 2;
    memcpy(rsp + 24, req + 40, 8);
    put32(rsp + 40, sec);
    put32(rsp + 44, frac);
}

static void test_request(void)
{
    uint8_t pkt[SNTP_PACKET_LEN];
    memset(pkt, 0xAA, sizeof(pkt));
    sntp_build_request(pkt, 0x11223344u, 0x55667788u);
    CHECK_INT(pkt[0], 0x23);
    for (int i = 1; i < 40; i++) CHECK_INT(pkt[i], 0);
    const uint8_t want[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
    CHECK(memcmp(pkt + 40, want, 8) == 0);
}

static void test_valid(void)
{
    uint8_t req[SNTP_PACKET_LEN], rsp[SNTP_PACKET_LEN];
    sntp_time_t t;
    sntp_build_request(req, 7, 9);
    good_reply(rsp, req, 0xED0D3F80u, 0x80000000u);
    CHECK(sntp_parse_response(rsp, sizeof(rsp), req, &t));
    CHECK_INT(t.unix_sec, 1768079616L);
    CHECK_INT(t.usec, 500000);
}

static void test_era1(void)
{
    uint8_t req[SNTP_PACKET_LEN], rsp[SNTP_PACKET_LEN];
    sntp_time_t t;
    sntp_build_request(req, 7, 9);
    good_reply(rsp, req, 0x00000010u, 0);
    CHECK(sntp_parse_response(rsp, sizeof(rsp), req, &t));
    CHECK_INT(t.unix_sec, 2085978496L + 16);
}

static void test_rejected(void)
{
    uint8_t req[SNTP_PACKET_LEN], rsp[SNTP_PACKET_LEN];
    sntp_time_t t;
    sntp_build_request(req, 7, 9);

    good_reply(rsp, req, 0xED0D3F80u, 0);
    CHECK(!sntp_parse_response(rsp, SNTP_PACKET_LEN - 1, req, &t));

    good_reply(rsp, req, 0xED0D3F80u, 0);
    rsp[0] = 0x23;
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));

    good_reply(rsp, req, 0xED0D3F80u, 0);
    rsp[1] = 0;
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));
    rsp[1] = 16;
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));
    rsp[1] = 15;
    CHECK(sntp_parse_response(rsp, sizeof(rsp), req, &t));

    good_reply(rsp, req, 0xED0D3F80u, 0);
    rsp[0] = 0xE4;
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));

    good_reply(rsp, req, 0xED0D3F80u, 0);
    rsp[30] ^= 0x01;
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));

    good_reply(rsp, req, 0, 0);
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));

    good_reply(rsp, req, 3908988800u - 1u, 0);
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));
    good_reply(rsp, req, 3908988800u, 0);
    CHECK(sntp_parse_response(rsp, sizeof(rsp), req, &t));
    good_reply(rsp, req, 3908988800u - 1u, 0);
    CHECK(!sntp_parse_response(rsp, sizeof(rsp), req, &t));
}

static void test_add_us(void)
{
    sntp_time_t t = { .unix_sec = 100, .usec = 900000 };
    sntp_time_add_us(&t, 250000);
    CHECK_INT(t.unix_sec, 101);
    CHECK_INT(t.usec, 150000);
    sntp_time_add_us(&t, -200000);
    CHECK_INT(t.unix_sec, 100);
    CHECK_INT(t.usec, 950000);
}

static void test_due(void)
{
    sntp_sched_t s;
    sntp_sched_reset(&s);
    CHECK(!sntp_due(&s, false, 1000));
    CHECK(sntp_due(&s, true, 0));

    sntp_sched_note(&s, false, 100);
    CHECK(!sntp_due(&s, true, 100 + SNTP_RETRY_S - 1));
    CHECK(sntp_due(&s, true, 100 + SNTP_RETRY_S));

    sntp_sched_note(&s, true, 200);
    CHECK(!sntp_due(&s, true, 200 + SNTP_RESYNC_S - 1));
    CHECK(sntp_due(&s, true, 200 + SNTP_RESYNC_S));
    CHECK(!sntp_due(&s, false, 200 + SNTP_RESYNC_S));

    sntp_sched_note(&s, false, 5000);
    CHECK(!sntp_due(&s, true, 5000 + SNTP_RETRY_S - 1));
    CHECK(sntp_due(&s, true, 5000 + SNTP_RETRY_S));

    sntp_sched_reset(&s);
    CHECK(sntp_due(&s, true, 0));
}

int main(void)
{
    test_request();
    test_valid();
    test_era1();
    test_rejected();
    test_add_us();
    test_due();
    return t_report("test_sntp");
}
