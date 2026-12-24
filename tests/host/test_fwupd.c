/*
 * tests/host/test_fwupd.c — fwupd's policy from the shipped apps/system/bin/companion/fwupd_core.c:
 * one refusal per rule, each with its own exit code and a text that names the cause, what
 * --force lifts and what it does not, the catalogue and image-header readers.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "fwupd_core.h"
#include "tassert.h"

#define SHA_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define SHA_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"

static companion_info_t info_of(const char *running)
{
    companion_info_t i;
    memset(&i, 0, sizeof(i));
    snprintf(i.id, sizeof(i.id), "c6");
    snprintf(i.chip, sizeof(i.chip), "esp32c6");
    snprintf(i.pinned, sizeof(i.pinned), "2.11.7");
    if (running) {
        snprintf(i.running, sizeof(i.running), "%s", running);
        i.running_valid = 1;
    }
    i.max_size = 1966080;
    i.recovery = COMPANION_RECOVERY_PHYSICAL;
    return i;
}

static fwupd_entry_t entry(void)
{
    fwupd_entry_t e;
    memset(&e, 0, sizeof(e));
    snprintf(e.id, sizeof(e.id), "esp_hosted_slave_c6_sdio");
    snprintf(e.chip, sizeof(e.chip), "esp32c6");
    snprintf(e.version, sizeof(e.version), "2.11.7");
    snprintf(e.sha256, sizeof(e.sha256), "%s", SHA_A);
    snprintf(e.min_running, sizeof(e.min_running), "2.3.0");
    e.size = 1237824;
    e.max_size = 1966080;
    e.recovery = COMPANION_RECOVERY_PHYSICAL;
    return e;
}

static fwupd_plan_t plan_of(const companion_info_t *i, const fwupd_entry_t *e)
{
    fwupd_plan_t p;
    memset(&p, 0, sizeof(p));
    p.info = i;
    p.entry = e;
    p.image_chip_id = 0x0D;
    p.image_version = "2.11.7";
    p.image_size = e->size;
    p.image_sha256 = SHA_A;
    p.battery_declared = false;
    p.battery_percent = -1;
    return p;
}

static int check(const fwupd_plan_t *p, char *msg)
{
    return fwupd_check(p, msg, 300);
}

static void test_happy(void)
{
    char m[300];
    companion_info_t i = info_of("2.3.2");
    fwupd_entry_t e = entry();
    fwupd_plan_t p = plan_of(&i, &e);
    CHECK_INT(check(&p, m), FWUPD_OK);

    companion_info_t unread = info_of(NULL);
    p = plan_of(&unread, &e);
    CHECK_INT(check(&p, m), FWUPD_OK);
}

static void test_each_refusal_has_its_own_code(void)
{
    char m[300];
    companion_info_t i = info_of("2.3.2");
    fwupd_entry_t e = entry();
    fwupd_plan_t p;

    p = plan_of(&i, &e);
    p.image_chip_id = 0x09;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_CHIP);
    CHECK(strstr(m, "esp32c6") != NULL);

    p = plan_of(&i, &e);
    p.image_sha256 = SHA_B;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_HASH);

    p = plan_of(&i, &e);
    p.image_size = e.size - 1;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_HASH);

    p = plan_of(&i, &e);
    p.image_version = "2.11.8";
    CHECK_INT(check(&p, m), FWUPD_REFUSE_VERSION);
    CHECK(strstr(m, "2.11.8") && strstr(m, "2.11.7"));

    i.max_size = 1000;
    p = plan_of(&i, &e);
    CHECK_INT(check(&p, m), FWUPD_REFUSE_SIZE);
    i.max_size = 1966080;

    companion_info_t same = info_of("2.11.7");
    p = plan_of(&same, &e);
    CHECK_INT(check(&p, m), FWUPD_REFUSE_UP_TO_DATE);

    companion_info_t old = info_of("2.2.9");
    p = plan_of(&old, &e);
    CHECK_INT(check(&p, m), FWUPD_REFUSE_TOO_OLD);
    CHECK(strstr(m, "2.3.0") != NULL);

    companion_info_t newer = info_of("2.12.0");
    p = plan_of(&newer, &e);
    CHECK_INT(check(&p, m), FWUPD_REFUSE_DOWNGRADE);

    companion_info_t norec = info_of("2.3.2");
    norec.recovery = COMPANION_RECOVERY_NONE;
    p = plan_of(&norec, &e);
    CHECK_INT(check(&p, m), FWUPD_REFUSE_NO_RECOVERY);

    p = plan_of(&i, &e);
    p.force = true;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_FORCE_REASON);
}

static void test_battery(void)
{
    char m[300];
    companion_info_t i = info_of("2.3.2");
    fwupd_entry_t e = entry();
    fwupd_plan_t p = plan_of(&i, &e);

    p.battery_declared = true;
    p.battery_percent = 29;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_BATTERY);
    CHECK(strstr(m, "29%") != NULL);
    p.battery_percent = -1;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_BATTERY);
    CHECK(strstr(m, "unreadable") != NULL);
    p.battery_percent = 30;
    CHECK_INT(check(&p, m), FWUPD_OK);

    p.battery_declared = false;
    p.battery_percent = 5;
    CHECK_INT(check(&p, m), FWUPD_OK);
}

static void test_force_lifts_only_downgrade_and_no_recovery(void)
{
    char m[300];
    fwupd_entry_t e = entry();

    companion_info_t newer = info_of("2.12.0");
    fwupd_plan_t p = plan_of(&newer, &e);
    p.force = true;
    p.reason = "bisecting a regression";
    CHECK_INT(check(&p, m), FWUPD_OK);

    companion_info_t norec = info_of("2.3.2");
    norec.recovery = COMPANION_RECOVERY_NONE;
    p = plan_of(&norec, &e);
    p.force = true;
    p.reason = "bench chip";
    CHECK_INT(check(&p, m), FWUPD_OK);

    companion_info_t i = info_of("2.3.2");
    p = plan_of(&i, &e);
    p.force = true;
    p.reason = "x";
    p.image_chip_id = 0x09;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_CHIP);
    p = plan_of(&i, &e);
    p.force = true;
    p.reason = "x";
    p.image_sha256 = SHA_B;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_HASH);
    p = plan_of(&i, &e);
    p.force = true;
    p.reason = "x";
    p.image_version = "2.11.8";
    CHECK_INT(check(&p, m), FWUPD_REFUSE_VERSION);

    companion_info_t same = info_of("2.11.7");
    p = plan_of(&same, &e);
    p.force = true;
    p.reason = "x";
    CHECK_INT(check(&p, m), FWUPD_REFUSE_UP_TO_DATE);

    companion_info_t old = info_of("2.2.9");
    p = plan_of(&old, &e);
    p.force = true;
    p.reason = "x";
    CHECK_INT(check(&p, m), FWUPD_REFUSE_TOO_OLD);

    p = plan_of(&i, &e);
    p.force = true;
    p.reason = "x";
    p.battery_declared = true;
    p.battery_percent = 10;
    CHECK_INT(check(&p, m), FWUPD_REFUSE_BATTERY);

    p = plan_of(&i, &e);
    p.force = true;
    p.reason = "";
    CHECK_INT(check(&p, m), FWUPD_REFUSE_FORCE_REASON);
}

static void test_confirm(void)
{
    char m[100];
    CHECK_INT(fwupd_confirm(false, false, m, sizeof(m)), FWUPD_REFUSE_NO_CONFIRM);
    CHECK_INT(fwupd_confirm(true, false, m, sizeof(m)), FWUPD_OK);
    CHECK_INT(fwupd_confirm(false, true, m, sizeof(m)), FWUPD_OK);
}

static void test_describe(void)
{
    char out[400];
    companion_info_t i = info_of("2.3.2");
    fwupd_entry_t e = entry();
    fwupd_plan_t p = plan_of(&i, &e);
    fwupd_describe(&p, out, sizeof(out));
    CHECK(strstr(out, "2.3.2 -> 2.11.7") != NULL);
    CHECK(strstr(out, "recovery if it fails: physical") != NULL);
    CHECK(strstr(out, "USB power") != NULL);
}

static void test_catalogue(void)
{
    const char *text =
        "{\"id\":\"other\",\"chip\":\"esp32s3\",\"version\":\"1.0.0\",\"sha256\":\"" SHA_B
        "\",\"size\":10,\"max_size\":20,\"min_running_version\":\"1.0.0\",\"recovery\":\"none\"}\n"
        "{\"id\":\"esp_hosted_slave_c6_sdio\",\"chip\":\"esp32c6\",\"version\":\"2.11.7\","
        "\"sha256\":\"" SHA_A "\",\"size\":1237824,\"max_size\":1966080,"
        "\"min_running_version\":\"2.3.0\",\"recovery\":\"physical\"}\n";
    fwupd_entry_t e;
    CHECK_INT(fwupd_catalogue_find(text, strlen(text), "esp_hosted_slave_c6_sdio", &e), 0);
    CHECK_STR(e.chip, "esp32c6");
    CHECK_STR(e.version, "2.11.7");
    CHECK_STR(e.sha256, SHA_A);
    CHECK_STR(e.min_running, "2.3.0");
    CHECK_INT((int)e.size, 1237824);
    CHECK_INT((int)e.max_size, 1966080);
    CHECK_INT(e.recovery, COMPANION_RECOVERY_PHYSICAL);

    CHECK_INT(fwupd_catalogue_find(text, strlen(text), "other", &e), 0);
    CHECK_INT(e.recovery, COMPANION_RECOVERY_NONE);
    CHECK_INT(fwupd_catalogue_find(text, strlen(text), "missing", &e), -1);
    CHECK_INT(fwupd_catalogue_find("", 0, "other", &e), -1);
    const char *bad = "{\"id\":\"x\",\"chip\":\"esp32c6\"}\n";
    CHECK_INT(fwupd_catalogue_find(bad, strlen(bad), "x", &e), -1);
}

static void test_image_header(void)
{
    uint8_t img[FWUPD_HEADER_BYTES];
    memset(img, 0, sizeof(img));
    img[0] = 0xE9;
    img[12] = 0x0D;
    img[32] = 0x32; img[33] = 0x54; img[34] = 0xCD; img[35] = 0xAB;
    memcpy(img + 48, "2.11.7", 7);
    fwupd_image_hdr_t h;
    CHECK_INT(fwupd_parse_image_header(img, sizeof(img), &h), 0);
    CHECK_INT(h.chip_id, 0x0D);
    CHECK_STR(h.version, "2.11.7");

    img[0] = 0x00;
    CHECK_INT(fwupd_parse_image_header(img, sizeof(img), &h), -1);
    img[0] = 0xE9;
    img[32] = 0;
    CHECK_INT(fwupd_parse_image_header(img, sizeof(img), &h), -1);
    CHECK_INT(fwupd_parse_image_header(img, 10, &h), -1);

    CHECK_INT(fwupd_chip_id("esp32c6"), 0x0D);
    CHECK_INT(fwupd_chip_id("esp32s3"), 0x09);
    CHECK_INT(fwupd_chip_id("stm32wb"), 0xFFFF);
}

static fwupd_cmd_t parse(fwupd_args_t *a, int argc, ...)
{
    static char *v[8];
    va_list ap;
    va_start(ap, argc);
    for (int i = 0; i < argc; i++) v[i] = va_arg(ap, char *);
    va_end(ap);
    return fwupd_parse_command(argc, v, a);
}

static void test_command_line(void)
{
    fwupd_args_t a;
    CHECK_INT(parse(&a, 0), FWUPD_CMD_CHECK);
    CHECK_INT(parse(&a, 2, "companion", "list"), FWUPD_CMD_LIST);
    CHECK_INT(parse(&a, 2, "companion", "check"), FWUPD_CMD_CHECK);
    CHECK_INT(parse(&a, 2, "companion", "update"), FWUPD_CMD_UPDATE);
    CHECK_INT(a.id == NULL && !a.dry_run && !a.yes && !a.force, 1);

    CHECK_INT(parse(&a, 6, "companion", "update", "c6", "--dry-run", "--force", "--reason=why"),
              FWUPD_CMD_UPDATE);
    CHECK_STR(a.id, "c6");
    CHECK_INT(a.dry_run && a.force && !a.yes, 1);
    CHECK_STR(a.reason, "why");
    CHECK_INT(parse(&a, 5, "companion", "update", "--yes", "--reason", "bisecting"), FWUPD_CMD_UPDATE);
    CHECK_STR(a.reason, "bisecting");
    CHECK_INT(a.yes, 1);

    CHECK_INT(parse(&a, 2, "companion", "get-devices"), FWUPD_CMD_BAD);
    CHECK_INT(parse(&a, 2, "companion", "get-updates"), FWUPD_CMD_BAD);
    CHECK_INT(parse(&a, 2, "companion", "apply"), FWUPD_CMD_BAD);
    CHECK_INT(parse(&a, 3, "companion", "list", "c6"), FWUPD_CMD_BAD);
    CHECK_INT(parse(&a, 3, "companion", "update", "--bogus"), FWUPD_CMD_BAD);
    CHECK_INT(parse(&a, 4, "companion", "update", "c6", "c7"), FWUPD_CMD_BAD);
}

static void test_pending_marker(void)
{
    char line[96];
    const char *id, *from, *target;

    CHECK_STR(FWUPD_PENDING_PATH, "/data/companion/pending");
    CHECK_INT(fwupd_pending_format(line, sizeof line, "c6", "2.3.2", "2.4.0"), 15);
    CHECK_STR(line, "c6 2.3.2 2.4.0\n");
    CHECK_INT(fwupd_pending_parse(line, &id, &from, &target), 0);
    CHECK_STR(id, "c6"); CHECK_STR(from, "2.3.2"); CHECK_STR(target, "2.4.0");

    char two[] = "c6 2.3.2\n";
    CHECK_INT(fwupd_pending_parse(two, &id, &from, &target), -1);
    char none[] = "c6";
    CHECK_INT(fwupd_pending_parse(none, &id, &from, &target), -1);
    char small[8];
    CHECK_INT(fwupd_pending_format(small, sizeof small, "c6", "2.3.2", "2.4.0"), -1);
}

int main(void)
{
    test_pending_marker();
    test_command_line();
    test_happy();
    test_each_refusal_has_its_own_code();
    test_battery();
    test_force_lifts_only_downgrade_and_no_recovery();
    test_confirm();
    test_describe();
    test_catalogue();
    test_image_header();
    return t_report("test_fwupd");
}
