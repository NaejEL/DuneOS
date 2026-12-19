/*
 * test_sub_file — SUBGHZ-02 AC1-AC5, AC10 and SUBGHZ-04 AC1-AC4, for
 * sdk/radio/sub_file.c.
 *
 * The SUBGHZ-02 cases construct their text in this file. The SUBGHZ-04 cases
 * read the tracked, hand-written fixtures under fixtures/subghz/ (never a
 * gitignored artefact, LEG-38), written from Flipper's public ".sub" format
 * description. The band check reaches the shipped cc1101_freq_word, so
 * sub_file.c and libcc1101.c are linked together here.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/sub_file.h"
#include "tassert.h"

/* AC2: a well-formed RAW file parses field-by-field and sample-by-sample, with
 * the durations of every RAW_Data line concatenated in order. */
static void test_parse_raw(void)
{
    static const char text[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Version: 1\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\n"
        "Protocol: RAW\n"
        "RAW_Data: 347 -376 347 -376\n"
        "RAW_Data: 100 -200\n";

    sub_meta_t m;
    int32_t s[16];
    size_t n = 0;
    CHECK_INT(sub_parse(text, strlen(text), &m, s, 16, &n), 0);
    CHECK_INT(m.frequency_hz, 433920000);
    CHECK_INT(m.preset, SUB_PRESET_OOK_650);
    CHECK(m.is_raw);
    CHECK(m.replayable);
    CHECK_STR(m.protocol, "RAW");
    CHECK_INT(n, 6);
    static const int32_t want[6] = { 347, -376, 347, -376, 100, -200 };
    for (int i = 0; i < 6; i++) CHECK_INT(s[i], want[i]);

    /* \r\n line endings and a trailing line without a newline parse the same. */
    static const char crlf[] =
        "Filetype: Flipper SubGhz RAW File\r\n"
        "Frequency: 315000000\r\n"
        "Preset: FuriHalSubGhzPresetOok270Async\r\n"
        "Protocol: RAW\r\n"
        "RAW_Data: 10 -20 30";
    CHECK_INT(sub_parse(crlf, strlen(crlf), &m, s, 16, &n), 0);
    CHECK_INT(m.frequency_hz, 315000000);
    CHECK_INT(m.preset, SUB_PRESET_OOK_270);
    CHECK_INT(n, 3);
    CHECK_INT(s[0], 10); CHECK_INT(s[1], -20); CHECK_INT(s[2], 30);
}

/* AC3: serialize a timing array + metadata, re-parse, get an equal structure. */
static void test_round_trip(void)
{
    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    m.frequency_hz = 315000000;
    m.preset = SUB_PRESET_2FSK_238;
    strcpy(m.protocol, "RAW");
    m.is_raw = true;

    int32_t samples[70];
    for (int i = 0; i < 70; i++) samples[i] = (i & 1) ? -(i + 1) : (i + 1);

    char out[2048];
    size_t written = 0;
    CHECK_INT(sub_serialize(&m, samples, 70, out, sizeof(out), &written), 0);
    CHECK(written > 0);
    CHECK_INT(out[written], '\0');

    sub_meta_t r;
    int32_t rs[70];
    size_t rn = 0;
    CHECK_INT(sub_parse(out, written, &r, rs, 70, &rn), 0);
    CHECK_INT(r.frequency_hz, m.frequency_hz);
    CHECK_INT(r.preset, m.preset);
    CHECK_STR(r.protocol, m.protocol);
    CHECK_INT(rn, 70);
    for (int i = 0; i < 70; i++) CHECK_INT(rs[i], samples[i]);

    /* A buffer too small is reported, not overflowed. */
    char tiny[8];
    CHECK_INT(sub_serialize(&m, samples, 70, tiny, sizeof(tiny), &written), -ENOSPC);
}

/* AC4: malformed inputs return -errno, never success. */
static void test_malformed(void)
{
    sub_meta_t m;
    int32_t s[16];
    size_t n;

    /* Missing Filetype. */
    static const char no_ft[] =
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\n"
        "Protocol: RAW\nRAW_Data: 1 -1\n";
    CHECK_INT(sub_parse(no_ft, strlen(no_ft), &m, s, 16, &n), -EINVAL);

    /* Unknown Filetype. */
    static const char bad_ft[] =
        "Filetype: Flipper SubGhz Nonsense\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 1 -1\n";
    CHECK_INT(sub_parse(bad_ft, strlen(bad_ft), &m, s, 16, &n), -EINVAL);

    /* Frequency outside every CC1101 band. */
    static const char oob[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 100000000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 1 -1\n";
    CHECK_INT(sub_parse(oob, strlen(oob), &m, s, 16, &n), -EINVAL);

    /* Unknown Preset (a Flipper modulation this chip layer has no set for). */
    static const char bad_preset[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetGFSK9_99KbAsync\nProtocol: RAW\nRAW_Data: 1 -1\n";
    CHECK_INT(sub_parse(bad_preset, strlen(bad_preset), &m, s, 16, &n), -ENOTSUP);

    /* A RAW_Data token that is not a signed integer. */
    static const char bad_tok[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n"
        "RAW_Data: 100 -200 xyz\n";
    CHECK_INT(sub_parse(bad_tok, strlen(bad_tok), &m, s, 16, &n), -EINVAL);

    /* A RAW file with no samples. */
    static const char empty[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n";
    CHECK_INT(sub_parse(empty, strlen(empty), &m, s, 16, &n), -EINVAL);

    /* More samples than the caller's buffer holds. */
    static const char big[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n"
        "RAW_Data: 1 -2 3 -4 5\n";
    CHECK_INT(sub_parse(big, strlen(big), &m, s, 2, &n), -E2BIG);
}

/* AC5: a Key file parses to its metadata and is flagged non-replayable. */
static void test_key_file(void)
{
    static const char text[] =
        "Filetype: Flipper SubGhz Key File\n"
        "Version: 1\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\n"
        "Protocol: Princeton\n"
        "Bit: 24\n"
        "Key: 00 00 00 00 00 12 34 56\n";

    sub_meta_t m;
    int32_t s[16];
    size_t n = 7;
    CHECK_INT(sub_parse(text, strlen(text), &m, s, 16, &n), 0);
    CHECK(!m.is_raw);
    CHECK(!m.replayable);
    CHECK_INT(m.frequency_hz, 433920000);
    CHECK_INT(m.preset, SUB_PRESET_OOK_650);
    CHECK_STR(m.protocol, "Princeton");
    CHECK_INT(m.bit, 24);
    CHECK_STR(m.key, "00 00 00 00 00 12 34 56");
    CHECK_INT(n, 0);
}

/* Preset helpers: name ↔ enum ↔ modulation. */
static void test_presets(void)
{
    sub_preset_t p;
    CHECK_INT(sub_preset_from_name("FuriHalSubGhzPresetOok650Async", &p), 0);
    CHECK_INT(p, SUB_PRESET_OOK_650);
    CHECK_INT(sub_preset_from_name("nope", &p), -ENOTSUP);
    CHECK_STR(sub_preset_canonical(SUB_PRESET_2FSK_476),
              "FuriHalSubGhzPreset2FSKDev476Async");
    CHECK_STR(sub_preset_short(SUB_PRESET_OOK_650), "OOK650");
    CHECK_INT(sub_preset_mod(SUB_PRESET_OOK_270), CC1101_MOD_OOK);
    CHECK_INT(sub_preset_mod(SUB_PRESET_2FSK_238), CC1101_MOD_2FSK);
}

/* AC10: the file-list filter and the selection-line format are the host model
 * of the app's browser. */
static void test_app_model(void)
{
    CHECK(sub_is_sub_filename("remote.sub"));
    CHECK(sub_is_sub_filename("REMOTE.SUB"));
    CHECK(sub_is_sub_filename(".sub"));
    CHECK(!sub_is_sub_filename("remote.txt"));
    CHECK(!sub_is_sub_filename("sub"));
    CHECK(!sub_is_sub_filename(""));

    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    m.frequency_hz = 433920000;
    m.preset = SUB_PRESET_OOK_650;
    strcpy(m.protocol, "RAW");
    char line[64];
    CHECK_INT(sub_format_meta(&m, line, sizeof(line)), 0);
    CHECK_STR(line, "433.920 MHz  OOK650  RAW");

    char small[4];
    CHECK_INT(sub_format_meta(&m, small, sizeof(small)), -EINVAL);
}

/* ----- SUBGHZ-04 ---------------------------------------------------------- */

#define FIXTURE_DIR "fixtures/subghz/"
#define BIG_SAMPLES 20000

static char    s_text[1 << 17];
static int32_t s_samples[BIG_SAMPLES];

static size_t slurp(const char *name, char *buf, size_t cap)
{
    char path[128];
    snprintf(path, sizeof(path), FIXTURE_DIR "%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "  cannot open %s\n", path); t_fail++; return 0; }
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n;
}

static void check_samples(const int32_t *got, const int32_t *want, size_t n)
{
    for (size_t i = 0; i < n; i++) CHECK_INT(got[i], want[i]);
}

static void test_fixture_raw_ook650(void)
{
    size_t len = slurp("raw_ook650.sub", s_text, sizeof(s_text));
    sub_meta_t m;
    size_t n = 0;
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, BIG_SAMPLES, &n), 0);
    CHECK_INT(m.frequency_hz, 433920000);
    CHECK_INT(m.preset, SUB_PRESET_OOK_650);
    CHECK_STR(m.preset_name, "FuriHalSubGhzPresetOok650Async");
    CHECK_STR(m.protocol, "RAW");
    CHECK(m.is_raw);
    CHECK(m.replayable);
    CHECK_INT(n, 16);
    static const int32_t first[8] = { 350, -380, 345, -375, 1020, -1050, 340, -370 };
    static const int32_t last[8]  = { 355, -9800, 360, -365, 1015, -1040, 348, -382 };
    check_samples(s_samples, first, 8);
    check_samples(s_samples + 8, last, 8);
}

static void test_fixture_raw_2fsk476(void)
{
    size_t len = slurp("raw_2fsk476.sub", s_text, sizeof(s_text));
    sub_meta_t m;
    size_t n = 0;
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, BIG_SAMPLES, &n), 0);
    CHECK_INT(m.frequency_hz, 868350000);
    CHECK_INT(m.preset, SUB_PRESET_2FSK_476);
    CHECK_INT(n, 8);
    static const int32_t want[8] = { 200, -210, 205, -195, 410, -405, 198, -1200 };
    check_samples(s_samples, want, 8);
}

static void test_fixture_raw_big(void)
{
    size_t len = slurp("raw_big.sub", s_text, sizeof(s_text));
    sub_meta_t m;
    size_t n = 0;
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, BIG_SAMPLES, &n), 0);
    CHECK_INT(n, 4101);
    CHECK_INT(m.preset, SUB_PRESET_OOK_650);
    static const int32_t first[8] = { 1050, -350, 350, -1050, 1050, -350, 350, -1050 };
    static const int32_t last[8]  = { -1050, 1050, -350, 1050, -350, 1050, -350, 350 };
    check_samples(s_samples, first, 8);
    check_samples(s_samples + n - 8, last, 8);

    /* The same file with a caller buffer one short is -E2BIG. */
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, 4100, &n), -E2BIG);
}

static void test_fixture_raw_custom(void)
{
    size_t len = slurp("raw_custom.sub", s_text, sizeof(s_text));
    sub_meta_t m;
    size_t n = 0;
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, BIG_SAMPLES, &n), 0);
    CHECK_INT(m.preset, SUB_PRESET_CUSTOM);
    CHECK_INT(m.frequency_hz, 315000000);
    CHECK_STR(m.custom_module, "CC1101");
    CHECK_INT(m.custom_len, 26);
    static const uint8_t data[26] = {
        0x02, 0x0D, 0x03, 0x47, 0x08, 0x32, 0x0B, 0x06, 0x10, 0x17, 0x12, 0x30, 0x11, 0x32,
        0x15, 0x04, 0x00, 0x00, 0x00, 0x12, 0x0E, 0x34, 0x60, 0xC5, 0xC1, 0xC0 };
    CHECK(memcmp(m.custom_data, data, 26) == 0);
    CHECK_INT(n, 8);

    cc1101_reg_t regs[8];
    uint8_t pa[8];
    size_t nr = 0;
    CHECK_INT(sub_custom_decode(&m, regs, 8, &nr, pa), 0);
    CHECK_INT(nr, 8);
    CHECK_INT(regs[0].addr, 0x02); CHECK_INT(regs[0].val, 0x0D);
    CHECK_INT(regs[7].addr, 0x15); CHECK_INT(regs[7].val, 0x04);
    CHECK_INT(pa[0], 0x00); CHECK_INT(pa[1], 0x12); CHECK_INT(pa[7], 0xC0);
    CHECK_INT(sub_custom_decode(&m, regs, 3, &nr, pa), -E2BIG);
}

static void test_fixture_key_princeton(void)
{
    size_t len = slurp("key_princeton.sub", s_text, sizeof(s_text));
    sub_meta_t m;
    size_t n = 9;
    CHECK_INT(sub_parse(s_text, len, &m, s_samples, BIG_SAMPLES, &n), 0);
    CHECK(!m.is_raw);
    CHECK(!m.replayable);
    CHECK_STR(m.protocol, "Princeton");
    CHECK_INT(m.bit, 24);
    CHECK_INT(m.te, 350);
    CHECK_INT(m.key_len, 8);
    static const uint8_t key[8] = { 0, 0, 0, 0, 0, 0xA5, 0xC3, 0xF0 };
    CHECK(memcmp(m.key_bytes, key, 8) == 0);
    CHECK_STR(m.key, "00 00 00 00 00 A5 C3 F0");
    CHECK_INT(n, 0);
}

static bool same_meta(const sub_meta_t *a, const sub_meta_t *b)
{
    return a->frequency_hz == b->frequency_hz && a->preset == b->preset &&
           strcmp(a->protocol, b->protocol) == 0 && a->is_raw == b->is_raw &&
           a->bit == b->bit && a->te == b->te && a->key_len == b->key_len &&
           memcmp(a->key_bytes, b->key_bytes, SUB_KEY_BYTES) == 0 &&
           a->custom_len == b->custom_len &&
           memcmp(a->custom_data, b->custom_data, SUB_CUSTOM_MAX) == 0 &&
           strcmp(a->custom_module, b->custom_module) == 0;
}

static void test_round_trip_every_fixture_and_canonical_bytes(void)
{
    static const char *names[] = { "raw_ook650.sub", "raw_2fsk476.sub", "raw_big.sub",
                                   "raw_custom.sub", "key_princeton.sub" };
    static char out[1 << 17];
    static int32_t again[BIG_SAMPLES];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t len = slurp(names[i], s_text, sizeof(s_text));
        sub_meta_t a, b;
        size_t na = 0, nb = 0, wn = 0;
        CHECK_INT(sub_parse(s_text, len, &a, s_samples, BIG_SAMPLES, &na), 0);
        CHECK_INT(sub_serialize(&a, s_samples, na, out, sizeof(out), &wn), 0);
        CHECK_INT(sub_parse(out, wn, &b, again, BIG_SAMPLES, &nb), 0);
        CHECK(same_meta(&a, &b));
        CHECK_INT(na, nb);
        CHECK(memcmp(s_samples, again, na * sizeof(int32_t)) == 0);
        /* The fixtures are the canonical text: LF endings, Flipper field
         * order, at most 512 values per RAW_Data line. */
        CHECK_INT(wn, len);
        CHECK(memcmp(out, s_text, len) == 0);
    }
}

typedef struct { const char *text; int want; const char *what; } bad_case_t;

static void test_errors_table_driven(void)
{
#define HDR_RAW "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\n" \
                "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n"
    static const bad_case_t cases[] = {
        { "Version: 1\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\n"
          "Protocol: RAW\nRAW_Data: 1 -1\n", -EINVAL, "missing Filetype" },
        { HDR_RAW "RAW_Data: 100 0 -200\n", -EINVAL, "a zero value" },
        { HDR_RAW "RAW_Data: 100 -2x0\n", -EINVAL, "a non-integer token" },
        { HDR_RAW "RAW_Data: 100 - 200\n", -EINVAL, "a lone sign" },
        { HDR_RAW "RAW_Data: 100 3000000000\n", -EINVAL, "a value past 32 bits" },
        { HDR_RAW "RAW_Data: 1 -2 3 -4 5 -6 7 -8 9\n", -E2BIG, "more samples than the buffer" },
        { "Filetype: Flipper SubGhz RAW File\nFrequency: 433920000\n"
          "Preset: FuriHalSubGhzPresetCustom\nCustom_preset_module: CC1101\n"
          "Custom_preset_data: 02 0D 2F 01 00 00 00 12 0E 34 60 C5 C1 C0\n"
          "Protocol: RAW\nRAW_Data: 1 -1\n", -EINVAL, "a custom register above 0x2E" },
        { "Filetype: Flipper SubGhz RAW File\nFrequency: 433920000\n"
          "Preset: FuriHalSubGhzPresetCustom\nCustom_preset_module: CC1101\n"
          "Custom_preset_data: 02 0D 03 47\nProtocol: RAW\nRAW_Data: 1 -1\n",
          -EINVAL, "custom data with no terminator or PATABLE" },
        { "Filetype: Flipper SubGhz RAW File\nFrequency: 433920000\n"
          "Preset: FuriHalSubGhzPresetCustom\nCustom_preset_module: CC1101\n"
          "Custom_preset_data: 02 0D 0Z 47 00 00 00 12 0E 34 60 C5 C1 C0\n"
          "Protocol: RAW\nRAW_Data: 1 -1\n", -EINVAL, "a non-hex custom byte" },
        { "Filetype: Flipper SubGhz RAW File\nFrequency: 433920000\n"
          "Preset: FuriHalSubGhzPresetCustom\nCustom_preset_module: SX1276\n"
          "Custom_preset_data: 02 0D 00 00 00 12 0E 34 60 C5 C1 C0\n"
          "Protocol: RAW\nRAW_Data: 1 -1\n", -ENOTSUP, "a custom module that is not a CC1101" },
        { "Filetype: Flipper SubGhz RAW File\nFrequency: 433920000\n"
          "Preset: FuriHalSubGhzPresetMSK99_97KbAsync\nProtocol: RAW\nRAW_Data: 1 -1\n",
          -ENOTSUP, "an unknown preset" },
        { HDR_RAW, -EINVAL, "a RAW file with no samples" },
    };
    sub_meta_t m;
    int32_t buf[8];
    size_t n;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int rc = sub_parse(cases[i].text, strlen(cases[i].text), &m, buf, 8, &n);
        if (rc != cases[i].want) fprintf(stderr, "  case: %s -> %d\n", cases[i].what, rc);
        CHECK_INT(rc, cases[i].want);
    }
}

/* AC4: a file of more than 64 KiB through a 2 KiB working buffer. */
typedef struct {
    const char *src;
    size_t      len;
    size_t      pos;
    size_t      reads;
    size_t      max_ask;
} chunk_src_t;

static size_t chunk_read(chunk_src_t *c, char *buf, size_t cap)
{
    c->reads++;
    if (cap > c->max_ask) c->max_ask = cap;
    size_t n = c->len - c->pos < cap ? c->len - c->pos : cap;
    memcpy(buf, c->src + c->pos, n);
    c->pos += n;
    return n;
}

static void test_a_file_over_64k_parses_through_a_2k_buffer(void)
{
    enum { N = 16000, WORK = 2048 };
    static char big[1 << 17];
    size_t len = 0;
    len += (size_t)snprintf(big + len, sizeof(big) - len,
        "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\n");
    for (int i = 0; i < N; i += SUB_RAW_LINE_VALUES) {
        len += (size_t)snprintf(big + len, sizeof(big) - len, "RAW_Data:");
        for (int j = i; j < i + SUB_RAW_LINE_VALUES && j < N; j++)
            len += (size_t)snprintf(big + len, sizeof(big) - len, " %d",
                                    (j & 1) ? -(50000 + j) : 50000 + j);
        len += (size_t)snprintf(big + len, sizeof(big) - len, "\n");
    }
    CHECK(len > 64 * 1024);

    chunk_src_t src = { big, len, 0, 0, 0 };
    char work[WORK];
    sub_meta_t m;
    sub_parser_t p;
    sub_parser_init(&p, &m, s_samples, BIG_SAMPLES);
    size_t got;
    while ((got = chunk_read(&src, work, sizeof(work))) > 0)
        sub_parser_feed(&p, work, got);
    size_t n = 0;
    CHECK_INT(sub_parser_finish(&p, &n), 0);
    CHECK_INT(n, N);
    CHECK_INT(src.max_ask, WORK);
    CHECK(src.reads > 32);
    CHECK_INT(s_samples[0], 50000);
    CHECK_INT(s_samples[N - 1], -(50000 + N - 1));
    CHECK(sizeof(p) < 600);

    /* Feeding byte by byte reaches the same result: no state hides in a chunk. */
    sub_meta_t m2;
    sub_parser_t p2;
    static int32_t s2[BIG_SAMPLES];
    sub_parser_init(&p2, &m2, s2, BIG_SAMPLES);
    for (size_t i = 0; i < len; i++) sub_parser_feed(&p2, big + i, 1);
    size_t n2 = 0;
    CHECK_INT(sub_parser_finish(&p2, &n2), 0);
    CHECK_INT(n2, N);
    CHECK(memcmp(s_samples, s2, N * sizeof(int32_t)) == 0);
}

static void test_key_serialisation_without_key_bytes_keeps_the_text(void)
{
    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    m.frequency_hz = 433920000;
    m.preset = SUB_PRESET_OOK_650;
    strcpy(m.protocol, "CAME");
    m.bit = 12;
    strcpy(m.key, "00 00 00 00 00 00 0A BC");
    char out[512];
    size_t w;
    CHECK_INT(sub_serialize(&m, NULL, 0, out, sizeof(out), &w), 0);
    CHECK(strstr(out, "Filetype: Flipper SubGhz Key File\n") == out);
    CHECK(strstr(out, "Key: 00 00 00 00 00 00 0A BC\n") != NULL);
    CHECK(strstr(out, "TE:") == NULL);
}

int main(void)
{
    test_parse_raw();
    test_round_trip();
    test_malformed();
    test_key_file();
    test_presets();
    test_app_model();
    test_fixture_raw_ook650();
    test_fixture_raw_2fsk476();
    test_fixture_raw_big();
    test_fixture_raw_custom();
    test_fixture_key_princeton();
    test_round_trip_every_fixture_and_canonical_bytes();
    test_errors_table_driven();
    test_a_file_over_64k_parses_through_a_2k_buffer();
    test_key_serialisation_without_key_bytes_keeps_the_text();
    return t_report("test_sub_file");
}
