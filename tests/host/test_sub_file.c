/*
 * test_sub_file — SUBGHZ-02 AC1-AC5, AC10, for sdk/radio/sub_file.c.
 *
 * Every ".sub" text asserted against is constructed in this file (LEG-38: no
 * fixture read, no gitignored artefact). The band check reaches the shipped
 * cc1101_freq_word, so sub_file.c and libcc1101.c are linked together here.
 */

#include <errno.h>
#include <stdint.h>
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

    /* Unknown Preset (Flipper's register-dump "Custom"). */
    static const char bad_preset[] =
        "Filetype: Flipper SubGhz RAW File\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetCustom\nProtocol: RAW\nRAW_Data: 1 -1\n";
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

int main(void)
{
    test_parse_raw();
    test_round_trip();
    test_malformed();
    test_key_file();
    test_presets();
    test_app_model();
    return t_report("test_sub_file");
}
