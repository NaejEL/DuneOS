/*
 * IR-02 — the shipped Flipper `.ir` parser, compiled from sdk/ir/ir_file.c.
 *
 * The buffer is a literal defined here (LEG-38); the test asserts the parsed
 * names, types, protocol, address/command, carrier, duty and raw data, and
 * that an unknown protocol is kept as unsendable rather than failing the file.
 */

#include "duneos/ir_decode.h"
#include "duneos/ir_file.h"
#include "tassert.h"

#include <errno.h>
#include <string.h>

/* CRLF, a BOM, a blank line, a Version and a trailing `#` are all present on
 * purpose: the parser must tolerate them. */
static const char IR[] =
    "\xEF\xBB\xBF"
    "Filetype: IR signals file\r\n"
    "Version: 1\r\n"
    "#\r\n"
    "name: Power\r\n"
    "type: parsed\r\n"
    "protocol: NEC\r\n"
    "address: 04 00 00 00\r\n"
    "command: 08 00 00 00\r\n"
    "\r\n"
    "#\r\n"
    "name: Vol_Up\r\n"
    "type: raw\r\n"
    "frequency: 38000\r\n"
    "duty_cycle: 0.330000\r\n"
    "data: 9000 4500 560 560 560 1690 560\r\n"
    "#\r\n"
    "name: Weird\r\n"
    "type: parsed\r\n"
    "protocol: Kaseikyo\r\n"
    "address: 01 02 03 04\r\n"
    "command: 05 06 07 08\r\n"
    "#\r\n";

static void test_parse(void)
{
    ir_file_record_t rec[8];
    int n = ir_file_parse(IR, strlen(IR), rec, 8);
    CHECK_INT(n, 3);
    if (n != 3) return;

    /* Record 0 — a parsed NEC frame, ready for the encoder. */
    CHECK_STR(rec[0].name, "Power");
    CHECK_INT(rec[0].type, IR_FILE_PARSED);
    CHECK_STR(rec[0].protocol, "NEC");
    CHECK_INT(rec[0].proto, IR_PROTO_NEC);
    CHECK(rec[0].sendable);
    CHECK_INT(rec[0].frame.address, 0x04);
    CHECK_INT(rec[0].frame.command, 0x08);
    CHECK_INT(rec[0].carrier_hz, 38000);
    CHECK_INT(rec[0].duty_pct, 33);

    /* Record 1 — a raw waveform, data decoded on demand. */
    CHECK_STR(rec[1].name, "Vol_Up");
    CHECK_INT(rec[1].type, IR_FILE_RAW);
    CHECK_INT(rec[1].carrier_hz, 38000);
    CHECK_INT(rec[1].duty_pct, 33);
    CHECK(rec[1].sendable);

    uint32_t data[16];
    int dn = ir_file_raw_decode(&rec[1], data, 16);
    CHECK_INT(dn, 7);
    const uint32_t want[] = { 9000, 4500, 560, 560, 560, 1690, 560 };
    for (int i = 0; i < dn && i < 7; i++) CHECK_INT(data[i], want[i]);

    /* ir_file_raw_decode rejects a non-raw record. */
    CHECK_INT(ir_file_raw_decode(&rec[0], data, 16), -EINVAL);
    CHECK_INT(ir_file_raw_decode(&rec[1], data, 2), -E2BIG);

    /* Record 2 — an unsupported protocol: kept, listed, not sendable. */
    CHECK_STR(rec[2].name, "Weird");
    CHECK_INT(rec[2].type, IR_FILE_PARSED);
    CHECK_STR(rec[2].protocol, "Kaseikyo");
    CHECK_INT(rec[2].proto, IR_PROTO_UNKNOWN);
    CHECK(!rec[2].sendable);
}

static void test_errors(void)
{
    ir_file_record_t rec[4];

    CHECK_INT(ir_file_parse(NULL, 10, rec, 4), -EINVAL);
    CHECK_INT(ir_file_parse(IR, strlen(IR), NULL, 4), -EINVAL);

    /* No Filetype header. */
    static const char no_hdr[] = "name: X\ntype: parsed\n";
    CHECK_INT(ir_file_parse(no_hdr, strlen(no_hdr), rec, 4), -EINVAL);

    /* A parsed record missing its command. */
    static const char broken[] =
        "Filetype: IR signals file\n#\nname: X\ntype: parsed\n"
        "protocol: NEC\naddress: 01 00 00 00\n#\n";
    CHECK_INT(ir_file_parse(broken, strlen(broken), rec, 4), -EINVAL);

    /* More records than the caller's array holds. */
    CHECK_INT(ir_file_parse(IR, strlen(IR), rec, 1), -E2BIG);
}

/* An empty but well-formed file (header only) parses to zero records. */
static void test_empty(void)
{
    static const char hdr_only[] = "Filetype: IR signals file\nVersion: 1\n";
    ir_file_record_t rec[4];
    CHECK_INT(ir_file_parse(hdr_only, strlen(hdr_only), rec, 4), 0);
}

int main(void)
{
    test_parse();
    test_errors();
    test_empty();
    return t_report("test_ir_file");
}
