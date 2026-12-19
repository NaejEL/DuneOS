/*
 * kernel/duneos_kernel/src/drivers/companion/companion_core.c — the update protocol of one
 * companion chip, compiled from the shipped source against a fake backend (hal_companion.h) and
 * a fake liveness guard. What is pinned: the verdict of a running version against the pinned
 * one; one updating opener; every out-of-order call is EINVAL and sends nothing; a backend that
 * does not answer is -ETIMEDOUT inside its own named liveness section, and no call aborts;
 * ACTIVATE is sent only to a slave from 2.6.0; ABORT never sends END.
 */

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "companion_core.h"
#include "duneos/hal_companion.h"
#include "duneos/liveness_guard.h"
#include "tassert.h"

#define PINNED "2.11.7"
#define SLOT   1966080u

/* ---- the fake backend ---------------------------------------------------- */

static struct {
    bool     version_valid;
    uint16_t major, minor, patch;
    int      rc_version, rc_begin, rc_write, rc_end, rc_activate, rc_reset;
    int      n_version, n_begin, n_write, n_end, n_activate, n_abort, n_reset;
    size_t   bytes;
} fake;

int hal_companion_get_version(unsigned idx, bool *valid, uint16_t *major, uint16_t *minor,
                              uint16_t *patch)
{
    (void)idx;
    fake.n_version++;
    if (fake.rc_version != 0)
        return fake.rc_version;
    *valid = fake.version_valid;
    *major = fake.major;
    *minor = fake.minor;
    *patch = fake.patch;
    return 0;
}

int hal_companion_update_begin(unsigned idx, uint32_t size)
{
    (void)idx; (void)size;
    fake.n_begin++;
    return fake.rc_begin;
}

int hal_companion_update_write(unsigned idx, const void *data, size_t len)
{
    (void)idx; (void)data;
    fake.n_write++;
    if (fake.rc_write == 0)
        fake.bytes += len;
    return fake.rc_write;
}

int hal_companion_update_end(unsigned idx)
{
    (void)idx;
    fake.n_end++;
    return fake.rc_end;
}

int hal_companion_update_activate(unsigned idx)
{
    (void)idx;
    fake.n_activate++;
    return fake.rc_activate;
}

int hal_companion_update_abort(unsigned idx)
{
    (void)idx;
    fake.n_abort++;
    return 0;
}

int hal_companion_reset(unsigned idx)
{
    (void)idx;
    fake.n_reset++;
    return fake.rc_reset;
}

/* ---- the fake liveness guard --------------------------------------------- */

#define MAX_SECTIONS 32
static struct { const char *name; uint32_t budget; } sections[MAX_SECTIONS];
static int n_enter, n_leave;

int duneos_liveness_guard_enter(const char *name, uint32_t budget_ms)
{
    if (n_enter < MAX_SECTIONS) {
        sections[n_enter].name = name;
        sections[n_enter].budget = budget_ms;
    }
    return ++n_enter;
}

void duneos_liveness_guard_leave(int token)
{
    (void)token;
    n_leave++;
}

/* ---- fixtures ------------------------------------------------------------ */

static const companion_desc_t desc = {
    .id = "c6", .chip = "esp32c6", .role = "radio", .backend = "esp_hosted_ota",
    .image = "esp_hosted_slave_c6_sdio", .pinned = PINNED, .max_size = SLOT,
    .recovery = COMPANION_RECOVERY_PHYSICAL,
};

static companion_dev_t dev;
static char image[4096];

static void fresh(unsigned major, unsigned minor, unsigned patch)
{
    memset(&fake, 0, sizeof(fake));
    fake.version_valid = true;
    fake.major = (uint16_t)major;
    fake.minor = (uint16_t)minor;
    fake.patch = (uint16_t)patch;
    n_enter = n_leave = 0;
    companion_init(&dev, &desc, 0);
}

static void write_all(uint32_t size)
{
    uint32_t sent = 0;
    while (sent < size) {
        ssize_t n = companion_write(&dev, image, size - sent);
        CHECK(n > 0);
        if (n <= 0)
            return;
        sent += (uint32_t)n;
    }
}

static int section_named(const char *name, uint32_t budget)
{
    int found = 0;
    for (int i = 0; i < n_enter && i < MAX_SECTIONS; i++)
        if (strcmp(sections[i].name, name) == 0 && sections[i].budget == budget)
            found++;
    return found;
}

/* ---- (a) the facts ------------------------------------------------------- */

static uint8_t verdict_of(unsigned major, unsigned minor, unsigned patch)
{
    companion_info_t info;
    fresh(major, minor, patch);
    CHECK_INT(companion_get_info(&dev, &info), 0);
    return info.verdict;
}

static void test_info_verdicts(void)
{
    CHECK_INT(verdict_of(2, 3, 2), COMPANION_VERDICT_UPDATE_AVAILABLE);
    CHECK_INT(verdict_of(2, 11, 6), COMPANION_VERDICT_UPDATE_AVAILABLE);
    CHECK_INT(verdict_of(2, 11, 7), COMPANION_VERDICT_MATCH);
    CHECK_INT(verdict_of(2, 11, 8), COMPANION_VERDICT_NEWER_THAN_PINNED);
    CHECK_INT(verdict_of(3, 0, 0), COMPANION_VERDICT_NEWER_THAN_PINNED);

    companion_info_t info;
    fresh(2, 3, 2);
    CHECK_INT(companion_get_info(&dev, &info), 0);
    CHECK_STR(info.id, "c6");
    CHECK_STR(info.chip, "esp32c6");
    CHECK_STR(info.role, "radio");
    CHECK_STR(info.backend, "esp_hosted_ota");
    CHECK_STR(info.image, "esp_hosted_slave_c6_sdio");
    CHECK_STR(info.pinned, PINNED);
    CHECK_STR(info.running, "2.3.2");
    CHECK_INT(info.running_valid, 1);
    CHECK_INT(info.state, COMPANION_STATE_IDLE);
    CHECK_INT(info.recovery, COMPANION_RECOVERY_PHYSICAL);
    CHECK_INT(info.max_size, SLOT);

    fresh(0, 0, 0);
    fake.version_valid = false;
    CHECK_INT(companion_get_info(&dev, &info), 0);
    CHECK_INT(info.verdict, COMPANION_VERDICT_UNREADABLE);
    CHECK_INT(info.running_valid, 0);
    CHECK_STR(info.running, "");
}

static void test_version_helpers(void)
{
    companion_version_t v;
    CHECK_INT(companion_version_parse("2.11.7", &v), 0);
    CHECK_INT(v.major, 2);
    CHECK_INT(v.minor, 11);
    CHECK_INT(v.patch, 7);
    CHECK_INT(companion_version_parse("2.11", &v), -1);
    CHECK_INT(companion_version_parse("2.11.7.1", &v), -1);
    CHECK_INT(companion_version_parse("2.x.7", &v), -1);
    CHECK_INT(companion_version_parse("", &v), -1);
    CHECK_INT(companion_version_parse(NULL, &v), -1);
    CHECK_INT(companion_version_parse("70000.1.1", &v), -1);

    char text[COMPANION_VERSION_MAX];
    companion_version_t big = { 65535, 10, 0 };
    companion_version_format(&big, text);
    CHECK_STR(text, "65535.10.0");

    CHECK_STR(companion_verdict_name(COMPANION_VERDICT_MATCH), "match");
    CHECK_STR(companion_verdict_name(COMPANION_VERDICT_UPDATE_AVAILABLE), "update-available");
    CHECK_STR(companion_verdict_name(COMPANION_VERDICT_NEWER_THAN_PINNED), "newer-than-pinned");
    CHECK_STR(companion_verdict_name(COMPANION_VERDICT_UNREADABLE), "unreadable");
}

/* ---- (b) one updating opener --------------------------------------------- */

static void test_one_updating_opener(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_open(&dev, O_RDONLY), 0);
    CHECK_INT(companion_open(&dev, O_RDONLY), 0);
    CHECK_INT(companion_open(&dev, O_RDWR), 0);
    CHECK_INT(companion_open(&dev, O_RDWR), -EBUSY);
    CHECK_INT(companion_open(&dev, O_WRONLY), -EBUSY);
    CHECK_INT(companion_open(&dev, O_RDONLY), 0);

    companion_close(&dev, O_RDONLY);
    CHECK_INT(companion_open(&dev, O_RDWR), -EBUSY);
    companion_close(&dev, O_RDWR);
    CHECK_INT(companion_open(&dev, O_WRONLY), 0);
}

/* ---- (c) out of order: EINVAL, and nothing is sent ------------------------ */

static void test_out_of_order_sends_nothing(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_write(&dev, image, 100), -EINVAL);
    CHECK_INT(companion_end(&dev), -EINVAL);
    CHECK_INT(companion_activate(&dev), -EINVAL);
    CHECK_INT(fake.n_write + fake.n_end + fake.n_activate + fake.n_begin, 0);

    CHECK_INT(companion_begin(&dev, 1000), 0);
    CHECK_INT(companion_end(&dev), -EINVAL);
    CHECK_INT(companion_activate(&dev), -EINVAL);
    CHECK_INT(fake.n_end + fake.n_activate, 0);

    write_all(600);
    CHECK_INT(companion_end(&dev), -EINVAL);
    CHECK_INT(fake.n_end, 0);

    write_all(400);
    CHECK_INT(companion_activate(&dev), -EINVAL);
    CHECK_INT(fake.n_activate, 0);
    CHECK_INT(companion_end(&dev), 0);
    CHECK_INT(fake.n_end, 1);
}

static void test_begin_checks(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 0), -EINVAL);
    CHECK_INT(companion_begin(&dev, SLOT + 1), -EINVAL);
    CHECK_INT(fake.n_begin, 0);
    CHECK_INT(companion_begin(&dev, SLOT), 0);
    CHECK_INT(companion_begin(&dev, 10), -EBUSY);
    CHECK_INT(fake.n_begin, 1);
}

static void test_write_is_chunked_and_bounded(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 3100), 0);
    CHECK_INT(companion_write(&dev, image, 3000), COMPANION_CHUNK_MAX);
    CHECK_INT(companion_write(&dev, image, 3000), COMPANION_CHUNK_MAX);
    CHECK_INT(companion_write(&dev, image, 3000), -EFBIG);
    CHECK_INT(fake.n_write, 2);
    CHECK_INT(companion_write(&dev, image, 100), 100);
    CHECK_INT(companion_write(&dev, image, 1), -EFBIG);
    CHECK_INT(companion_write(&dev, image, 0), 0);
    CHECK_INT(fake.bytes, 3100);
    CHECK_INT(companion_end(&dev), 0);
}

/* ---- (d) a companion that does not answer --------------------------------- */

static void test_unanswered_calls_time_out_inside_their_budget(void)
{
    companion_info_t info;

    fresh(2, 3, 2);
    fake.rc_version = -ETIMEDOUT;
    CHECK_INT(companion_get_info(&dev, &info), -ETIMEDOUT);
    CHECK_INT(section_named("companion/info", COMPANION_BUDGET_INFO_MS), 1);

    fresh(2, 3, 2);
    fake.rc_begin = -ETIMEDOUT;
    CHECK_INT(companion_begin(&dev, 100), -ETIMEDOUT);
    CHECK_INT(section_named("companion/begin", COMPANION_BUDGET_BEGIN_MS), 1);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);

    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 100), 0);
    fake.rc_write = -ETIMEDOUT;
    CHECK_INT(companion_write(&dev, image, 100), -ETIMEDOUT);
    CHECK_INT(section_named("companion/write", COMPANION_BUDGET_WRITE_MS), 1);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);
    CHECK_INT(fake.n_abort, 1);

    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 100), 0);
    write_all(100);
    fake.rc_end = -ETIMEDOUT;
    CHECK_INT(companion_end(&dev), -ETIMEDOUT);
    CHECK_INT(section_named("companion/end", COMPANION_BUDGET_END_MS), 1);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);

    fresh(2, 11, 7);
    CHECK_INT(companion_begin(&dev, 100), 0);
    write_all(100);
    CHECK_INT(companion_end(&dev), 0);
    fake.rc_activate = -ETIMEDOUT;
    CHECK_INT(companion_activate(&dev), -ETIMEDOUT);
    CHECK_INT(section_named("companion/activate", COMPANION_BUDGET_ACTIVATE_MS), 1);

    fresh(2, 3, 2);
    fake.rc_reset = -ETIMEDOUT;
    CHECK_INT(companion_reset(&dev), -ETIMEDOUT);
    CHECK_INT(section_named("companion/reset", COMPANION_BUDGET_RESET_MS), 1);

    /* Every section opened was closed: nothing was left to expire into a reboot, and the
     * calls returned instead of blocking. */
    CHECK_INT(n_enter, n_leave);
}

static void test_each_backend_call_has_its_own_section(void)
{
    fresh(2, 11, 7);
    CHECK_INT(companion_begin(&dev, 3000), 0);
    write_all(3000);
    CHECK_INT(companion_end(&dev), 0);
    CHECK_INT(companion_activate(&dev), 0);
    /* a version read and a begin, two writes, an end and an activate: one section each */
    CHECK_INT(n_enter, 6);
    CHECK_INT(n_enter, n_leave);
    CHECK_INT(section_named("companion/write", COMPANION_BUDGET_WRITE_MS), 2);
}

/* ---- (e) ACTIVATE only from a slave that has the call --------------------- */

static int activate_calls(bool valid, unsigned major, unsigned minor, unsigned patch)
{
    fresh(major, minor, patch);
    fake.version_valid = valid;
    CHECK_INT(companion_begin(&dev, 100), 0);
    write_all(100);
    CHECK_INT(companion_end(&dev), 0);
    CHECK_INT(companion_activate(&dev), 0);
    CHECK_INT(dev.state, COMPANION_STATE_ACTIVATED);
    return fake.n_activate;
}

static void test_activate_follows_the_running_version(void)
{
    CHECK_INT(activate_calls(true, 2, 3, 2), 0);
    CHECK_INT(activate_calls(true, 2, 5, 99), 0);
    CHECK_INT(activate_calls(true, 1, 9, 9), 0);
    CHECK_INT(activate_calls(true, 2, 6, 0), 1);
    CHECK_INT(activate_calls(true, 2, 11, 7), 1);
    CHECK_INT(activate_calls(true, 3, 0, 0), 1);
    CHECK_INT(activate_calls(false, 0, 0, 0), 0);

    companion_version_t v = { 2, 5, 9 };
    CHECK_INT(companion_activate_needed(1, &v), 0);
    v.minor = 6;
    v.patch = 0;
    CHECK_INT(companion_activate_needed(1, &v), 1);
    CHECK_INT(companion_activate_needed(0, &v), 0);
}

/* ---- (f) ABORT ------------------------------------------------------------ */

static void test_abort_after_a_partial_write(void)
{
    companion_info_t info;

    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 1000), 0);
    write_all(600);
    CHECK_INT(companion_abort(&dev), 0);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);
    CHECK_INT(fake.n_end, 0);
    CHECK_INT(fake.n_abort, 1);
    CHECK_INT(companion_get_info(&dev, &info), 0);
    CHECK_INT(info.state, COMPANION_STATE_IDLE);
    CHECK_INT(info.written, 0);
    CHECK_INT(companion_end(&dev), -EINVAL);
    CHECK_INT(fake.n_end, 0);

    CHECK_INT(companion_abort(&dev), 0);
    CHECK_INT(fake.n_abort, 1);

    CHECK_INT(companion_begin(&dev, 1000), 0);
}

static void test_closing_the_updater_drops_a_half_written_image(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_open(&dev, O_RDWR), 0);
    CHECK_INT(companion_begin(&dev, 1000), 0);
    write_all(600);
    companion_close(&dev, O_RDWR);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);
    CHECK_INT(fake.n_abort, 1);
    CHECK_INT(fake.n_end, 0);
    CHECK_INT(companion_open(&dev, O_RDWR), 0);

    /* an image that was written and ended is not dropped by closing */
    fresh(2, 3, 2);
    CHECK_INT(companion_open(&dev, O_RDWR), 0);
    CHECK_INT(companion_begin(&dev, 100), 0);
    write_all(100);
    CHECK_INT(companion_end(&dev), 0);
    companion_close(&dev, O_RDWR);
    CHECK_INT(fake.n_abort, 0);
    CHECK_INT(dev.state, COMPANION_STATE_IDLE);
}

static void test_reset_is_refused_mid_update(void)
{
    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 100), 0);
    CHECK_INT(companion_reset(&dev), -EBUSY);
    CHECK_INT(fake.n_reset, 0);
    CHECK_INT(companion_abort(&dev), 0);
    CHECK_INT(companion_reset(&dev), 0);
    CHECK_INT(fake.n_reset, 1);
}

static void test_info_during_an_update_asks_the_chip_nothing(void)
{
    companion_info_t info;
    fresh(2, 3, 2);
    CHECK_INT(companion_begin(&dev, 1000), 0);
    int reads = fake.n_version;
    write_all(500);
    CHECK_INT(companion_get_info(&dev, &info), 0);
    CHECK_INT(fake.n_version, reads);
    CHECK_INT(info.state, COMPANION_STATE_WRITING);
    CHECK_INT(info.written, 500);
    CHECK_INT(info.size, 1000);
    CHECK_STR(info.running, "2.3.2");
}

int main(void)
{
    memset(image, 0xA5, sizeof(image));
    test_info_verdicts();
    test_version_helpers();
    test_one_updating_opener();
    test_out_of_order_sends_nothing();
    test_begin_checks();
    test_write_is_chunked_and_bounded();
    test_unanswered_calls_time_out_inside_their_budget();
    test_each_backend_call_has_its_own_section();
    test_activate_follows_the_running_version();
    test_abort_after_a_partial_write();
    test_closing_the_updater_drops_a_half_written_image();
    test_reset_is_refused_mid_update();
    test_info_during_an_update_asks_the_chip_nothing();
    return t_report("test_companion");
}
