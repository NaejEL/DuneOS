/*
 * ping's matching unit (apps/system/bin/ping/ping_match.c), compiled as shipped: what one datagram
 * read from the raw ICMP socket is. The socket hands over every ICMP datagram the host receives
 * with its IP header, so only our own echo reply may end a sequence's wait.
 */
#include <string.h>

#include "ping_match.h"
#include "tassert.h"

#define ID  0xD0E5
#define SEQ 3

static size_t datagram(uint8_t *b, size_t ihl_words, uint8_t type, uint8_t code, uint16_t id,
                       uint16_t seq, size_t data_len)
{
    const size_t iphlen = ihl_words * 4;
    memset(b, 0, 128);
    b[0] = (uint8_t)(0x40 | ihl_words);
    b[8] = 61;
    b[9] = 1;
    uint8_t *icmp = b + iphlen;
    icmp[0] = type;
    icmp[1] = code;
    icmp[4] = (uint8_t)(id >> 8);
    icmp[5] = (uint8_t)id;
    icmp[6] = (uint8_t)(seq >> 8);
    icmp[7] = (uint8_t)seq;
    memset(icmp + 8, 0x42, data_len);
    return iphlen + 8 + data_len;
}

static void test_our_echo_reply_matches(void)
{
    uint8_t b[128];
    size_t n = datagram(b, 5, 0, 0, ID, SEQ, 56);
    ping_info_t in;
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_REPLY);
    CHECK_INT(in.iphlen, 20);
    CHECK_INT(in.ttl, 61);
    CHECK_INT(in.type, 0);
    CHECK_INT(in.id, ID);
    CHECK_INT(in.seq, SEQ);
}

static void test_another_id_or_seq_is_not_ours(void)
{
    uint8_t b[128];
    ping_info_t in;
    size_t n = datagram(b, 5, 0, 0, 0x1234, SEQ, 56);
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_OTHER);
    CHECK_INT(in.id, 0x1234);
    n = datagram(b, 5, 0, 0, ID, SEQ - 1, 56);
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_OTHER);
    CHECK_INT(in.seq, SEQ - 1);
}

static void test_an_echo_request_is_not_a_reply(void)
{
    uint8_t b[128];
    ping_info_t in;
    size_t n = datagram(b, 5, 8, 0, ID, SEQ, 56);
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_OTHER);
    CHECK_INT(in.type, 8);
}

static void test_an_icmp_error_is_reported_not_matched(void)
{
    uint8_t b[128];
    ping_info_t in;
    size_t n = datagram(b, 5, 3, 1, 0, 0, 28);
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_OTHER);
    CHECK_INT(in.type, 3);
    CHECK_INT(in.code, 1);
}

static void test_a_short_datagram_is_malformed(void)
{
    uint8_t b[128];
    ping_info_t in;
    size_t n = datagram(b, 5, 0, 0, ID, SEQ, 56);
    CHECK_INT(ping_classify(b, 0, ID, SEQ, &in), PING_MALFORMED);
    CHECK_INT(ping_classify(b, 19, ID, SEQ, &in), PING_MALFORMED);
    CHECK_INT(ping_classify(b, 27, ID, SEQ, &in), PING_MALFORMED);   /* IP header, 7 ICMP bytes */
    CHECK_INT(ping_classify(b, 28, ID, SEQ, &in), PING_REPLY);        /* header only is enough */
    CHECK_INT(ping_classify(NULL, n, ID, SEQ, &in), PING_MALFORMED);
    b[0] = 0x65;                                                      /* not IPv4 */
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_MALFORMED);
    b[0] = 0x44;                                                      /* IHL below the minimum */
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_MALFORMED);
}

static void test_ip_options_move_the_icmp_header(void)
{
    uint8_t b[128];
    ping_info_t in;
    size_t n = datagram(b, 7, 0, 0, ID, SEQ, 56);
    CHECK_INT(ping_classify(b, n, ID, SEQ, &in), PING_REPLY);
    CHECK_INT(in.iphlen, 28);

    /* Options claimed past the end of the datagram. */
    CHECK_INT(ping_classify(b, 30, ID, SEQ, &in), PING_MALFORMED);
    b[0] = 0x4f;
    CHECK_INT(ping_classify(b, 40, ID, SEQ, &in), PING_MALFORMED);
}

static void test_no_out_pointer_is_fine(void)
{
    uint8_t b[128];
    size_t n = datagram(b, 5, 0, 0, ID, SEQ, 56);
    CHECK_INT(ping_classify(b, n, ID, SEQ, NULL), PING_REPLY);
}

int main(void)
{
    test_our_echo_reply_matches();
    test_another_id_or_seq_is_not_ours();
    test_an_echo_request_is_not_a_reply();
    test_an_icmp_error_is_reported_not_matched();
    test_a_short_datagram_is_malformed();
    test_ip_options_move_the_icmp_header();
    test_no_out_pointer_is_fine();
    return t_report("test_ping_match");
}
