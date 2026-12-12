#include "tvbgone_model.h"

/*
 * A curated, hand-reviewed set of consumer TV/monitor power-toggle codes, one
 * sweep of which switches most nearby displays off — the signature TV-B-Gone
 * feature, with no SD file (unlike ir_remote, which replays user .ir captures).
 *
 * Parsed frames only: each is a published NEC / RC5 / Sony SIRC power or
 * standby code for the brand named. Panasonic, Sharp and a few others use
 * protocols the SDK encoders do not yet produce, and are left out rather than
 * faked. Field widths follow ir_encode.c: NEC address/command are 8-bit
 * (NEC-ext address 16-bit), RC5 address 5-bit / command 6-bit (RC5X sets the
 * 7th command bit, 0x40 | 6), SIRC command 7-bit with a 5- or 8-bit address.
 *
 * The on-air truth of any one code is the AC8 hardware run on the T-Embed; what
 * CI proves is that every entry encodes to a valid mode2 run and round-trips
 * (test_tvbgone, AC4/AC5). Keep the list modest — bounded flash, bounded encode
 * buffer — and parsed-only (LEG-37: no large raw waveforms on the stack).
 */
const tvbgone_code_t TVBGONE_CODES[] = {
    /* ----- NEC and NEC-extended -------------------------------------------- */
    { "LG",           { .proto = IR_PROTO_NEC,     .address = 0x04,   .command = 0x08, .bits = 32 } },
    { "LG alt",       { .proto = IR_PROTO_NEC,     .address = 0x04,   .command = 0xC5, .bits = 32 } },
    { "Samsung",      { .proto = IR_PROTO_NEC_EXT, .address = 0x0707, .command = 0x02, .bits = 32 } },
    { "Samsung alt",  { .proto = IR_PROTO_NEC_EXT, .address = 0xE0E0, .command = 0x40, .bits = 32 } },
    { "Toshiba",      { .proto = IR_PROTO_NEC,     .address = 0x40,   .command = 0x12, .bits = 32 } },
    { "Toshiba ext",  { .proto = IR_PROTO_NEC_EXT, .address = 0x4040, .command = 0x12, .bits = 32 } },
    { "JVC",          { .proto = IR_PROTO_NEC,     .address = 0x03,   .command = 0x17, .bits = 32 } },
    { "Hitachi",      { .proto = IR_PROTO_NEC,     .address = 0x01,   .command = 0x47, .bits = 32 } },
    { "TCL",          { .proto = IR_PROTO_NEC,     .address = 0x02,   .command = 0x54, .bits = 32 } },
    { "Hisense",      { .proto = IR_PROTO_NEC_EXT, .address = 0x00FD, .command = 0x48, .bits = 32 } },
    { "Insignia",     { .proto = IR_PROTO_NEC,     .address = 0x44,   .command = 0x08, .bits = 32 } },
    { "Westinghouse", { .proto = IR_PROTO_NEC,     .address = 0x40,   .command = 0x0C, .bits = 32 } },
    { "Sanyo",        { .proto = IR_PROTO_NEC,     .address = 0x1C,   .command = 0x4D, .bits = 32 } },
    { "Vizio",        { .proto = IR_PROTO_NEC_EXT, .address = 0x2000, .command = 0x0A, .bits = 32 } },
    { "Apple TV",     { .proto = IR_PROTO_NEC,     .address = 0xEE,   .command = 0x34, .bits = 32 } },
    { "Yamaha",       { .proto = IR_PROTO_NEC,     .address = 0x5E,   .command = 0x1F, .bits = 32 } },
    { "Onkyo",        { .proto = IR_PROTO_NEC,     .address = 0x4B,   .command = 0x12, .bits = 32 } },
    { "Daewoo",       { .proto = IR_PROTO_NEC,     .address = 0x08,   .command = 0x0C, .bits = 32 } },
    { "RCA",          { .proto = IR_PROTO_NEC,     .address = 0x01,   .command = 0x3A, .bits = 32 } },
    { "Pioneer",      { .proto = IR_PROTO_NEC,     .address = 0xA5,   .command = 0x1C, .bits = 32 } },
    { "Denon",        { .proto = IR_PROTO_NEC,     .address = 0x02,   .command = 0x14, .bits = 32 } },
    { "Element",      { .proto = IR_PROTO_NEC,     .address = 0x00,   .command = 0x08, .bits = 32 } },
    { "Sceptre",      { .proto = IR_PROTO_NEC_EXT, .address = 0x1008, .command = 0x02, .bits = 32 } },
    { "Haier",        { .proto = IR_PROTO_NEC_EXT, .address = 0x8808, .command = 0x08, .bits = 32 } },
    { "Sylvania",     { .proto = IR_PROTO_NEC,     .address = 0x3A,   .command = 0x0C, .bits = 32 } },
    { "Funai",        { .proto = IR_PROTO_NEC,     .address = 0x28,   .command = 0x02, .bits = 32 } },
    { "Emerson",      { .proto = IR_PROTO_NEC,     .address = 0x1E,   .command = 0x02, .bits = 32 } },
    { "Proscan",      { .proto = IR_PROTO_NEC,     .address = 0x01,   .command = 0x0D, .bits = 32 } },

    /* ----- Philips-family RC5 / RC5X --------------------------------------- */
    { "Philips",      { .proto = IR_PROTO_RC5,  .address = 0x00, .command = 0x0C, .bits = 14 } },
    { "Philips tgl",  { .proto = IR_PROTO_RC5,  .address = 0x00, .command = 0x0C, .bits = 14, .toggle = true } },
    { "Marantz",      { .proto = IR_PROTO_RC5,  .address = 0x10, .command = 0x0C, .bits = 14 } },
    { "Loewe",        { .proto = IR_PROTO_RC5,  .address = 0x00, .command = 0x0C, .bits = 14 } },
    { "Grundig",      { .proto = IR_PROTO_RC5,  .address = 0x01, .command = 0x0C, .bits = 14 } },
    { "Philips VCR",  { .proto = IR_PROTO_RC5X, .address = 0x05, .command = 0x4C, .bits = 14 } },

    /* ----- Sony SIRC ------------------------------------------------------- */
    { "Sony TV",      { .proto = IR_PROTO_SIRC12, .address = 0x01, .command = 0x15, .bits = 12 } },
    { "Sony TV off",  { .proto = IR_PROTO_SIRC12, .address = 0x01, .command = 0x2E, .bits = 12 } },
    { "Sony TV on",   { .proto = IR_PROTO_SIRC12, .address = 0x01, .command = 0x2F, .bits = 12 } },
    { "Sony amp",     { .proto = IR_PROTO_SIRC12, .address = 0x0C, .command = 0x15, .bits = 12 } },
    { "Sony proj",    { .proto = IR_PROTO_SIRC15, .address = 0x9A, .command = 0x15, .bits = 15 } },
    { "Sony BD",      { .proto = IR_PROTO_SIRC20, .address = 0x1A, .command = 0x15, .extended = 0x58, .bits = 20 } },
};

const size_t TVBGONE_CODE_COUNT = sizeof(TVBGONE_CODES) / sizeof(TVBGONE_CODES[0]);

uint32_t tvbgone_carrier_hz(ir_proto_t proto)
{
    return (proto == IR_PROTO_RC5 || proto == IR_PROTO_RC5X) ? 36000u : 38000u;
}

uint32_t tvbgone_duty_pct(ir_proto_t proto)
{
    (void)proto;
    return 33u;
}

void tvbgone_sweep_init(tvbgone_sweep_t *s, int count)
{
    s->next  = 0;
    s->count = count < 0 ? 0 : count;
}

int tvbgone_sweep_current(const tvbgone_sweep_t *s)
{
    return s->next < s->count ? s->next : -1;
}

bool tvbgone_sweep_done(const tvbgone_sweep_t *s)
{
    return s->next >= s->count;
}

void tvbgone_sweep_advance(tvbgone_sweep_t *s)
{
    if (s->next < s->count) s->next++;
}

int tvbgone_sweep_sent(const tvbgone_sweep_t *s)
{
    return s->next;
}
