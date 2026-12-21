/*
 * sdk/net/drive_remote.c as shipped: command parsing, the token, the lockout, the driver
 * lease, sequence ordering, action names and the end of a session, on a fake clock.
 */
#include <math.h>
#include <string.h>

#include "duneos/drive_remote.h"
#include "tassert.h"

static const uint8_t k_bytes[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static const char *const k_actions[] = { "r90", "spin" };

static void fresh(drive_remote_t *d)
{
    drive_remote_init(d);
    drive_remote_token_make(d, k_bytes);
}

static void test_parse(void)
{
    drive_remote_cmd_t c;
    CHECK_INT(drive_remote_parse_cmd("s=0.5&t=-0.25&q=7&c=ab12", &c), 0);
    CHECK(fabsf(c.speed - 0.5f) < 1e-6f);
    CHECK(fabsf(c.turn + 0.25f) < 1e-6f);
    CHECK_INT(c.seq, 7);
    CHECK_STR(c.client, "ab12");

    static const char *const bad[] = {
        "t=0&q=1&c=a", "s=0&q=1&c=a", "s=0&t=0&c=a", "s=0&t=0&q=1",
        "s=1.01&t=0&q=1&c=a", "s=0&t=-1.5&q=1&c=a", "s=nan&t=0&q=1&c=a", "s=0&t=inf&q=1&c=a",
        "s=&t=0&q=1&c=a", "s=0&t=&q=1&c=a", "s=0&t=0&q=&c=a", "s=0.5x&t=0&q=1&c=a",
        "s=1e0&t=0&q=1&c=a", "s=0&t=0&q=1x&c=a", "s=0&t=0&q=-1&c=a", "s=0&t=0&q=1&c=",
        "s=0&t=0&q=1&c=a-b", "s=0&t=0&q=1&c=0123456789abcdefg", "s=0&t=0&q=99999999999&c=a",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK_INT(drive_remote_parse_cmd(bad[i], &c), 400);

    CHECK_INT(drive_remote_parse_cmd("s=-1&t=1&q=0&c=0123456789abcdef", &c), 0);
    CHECK_INT(drive_remote_parse_cmd("s=1.000&t=0&q=4294967295&c=Z", &c), 0);

    drive_remote_t d;
    fresh(&d);
    drive_remote_result_t r = drive_remote_command(&d, 0, "k=23456789&s=2&t=0&q=1&c=a", NULL, 0);
    CHECK_INT(r.status, 400);
    CHECK(!r.post);
}

static void test_token(void)
{
    drive_remote_t d;
    fresh(&d);
    CHECK_STR(drive_remote_token(&d), "23456789");

    const char alphabet[] = DRIVE_REMOTE_ALPHABET;
    CHECK_INT(strlen(alphabet), 32);
    CHECK(strpbrk(alphabet, "0O1IL") == NULL);
    bool seen[32] = { false };
    for (int base = 0; base < 32; base += 8) {
        uint8_t b[8];
        for (int i = 0; i < 8; i++) b[i] = (uint8_t)(0xE0 | (base + i));
        drive_remote_t t;
        drive_remote_init(&t);
        drive_remote_token_make(&t, b);
        for (int i = 0; i < 8; i++) {
            const char *p = strchr(alphabet, drive_remote_token(&t)[i]);
            CHECK(p != NULL);
            if (p) seen[p - alphabet] = true;
        }
    }
    for (int i = 0; i < 32; i++) CHECK(seen[i]);

    drive_remote_result_t r = drive_remote_status(&d, 0, "c=a");
    CHECK_INT(r.status, 403);
    r = drive_remote_status(&d, 0, "k=2345678&c=a");
    CHECK_INT(r.status, 403);
    r = drive_remote_status(&d, 0, "k=23456780&c=a");
    CHECK_INT(r.status, 403);
    r = drive_remote_status(&d, 0, "k=234567899&c=a");
    CHECK_INT(r.status, 403);
    r = drive_remote_status(&d, 0, "k=23456789&c=a");
    CHECK_INT(r.status, 200);
}

static void test_lockout(void)
{
    drive_remote_t d;
    fresh(&d);
    for (int i = 0; i < 5; i++) {
        drive_remote_result_t r = drive_remote_status(&d, (uint32_t)(i * 1000), "k=BADBADBA");
        CHECK_INT(r.status, 403);
    }
    CHECK_INT(drive_remote_status(&d, 5000, "k=23456789").status, 429);
    CHECK_INT(drive_remote_command(&d, 9000, "k=23456789&s=0&t=0&q=1&c=a", NULL, 0).status, 429);
    CHECK_INT(drive_remote_status(&d, 13000, "k=BADBADBA").status, 429);
    CHECK_INT(drive_remote_status(&d, 13999, "k=23456789").status, 429);
    CHECK_INT(drive_remote_status(&d, 14000, "k=23456789").status, 200);

    fresh(&d);
    for (int i = 0; i < 4; i++) CHECK_INT(drive_remote_status(&d, (uint32_t)(i * 3000), "k=BADBADBA").status, 403);
    CHECK_INT(drive_remote_status(&d, 12000, "k=BADBADBA").status, 403);
    CHECK_INT(drive_remote_status(&d, 12001, "k=23456789").status, 200);
}

static void test_lease(void)
{
    drive_remote_t d;
    fresh(&d);
    drive_remote_result_t r = drive_remote_command(&d, 1000, "k=23456789&s=0.5&t=0&q=1&c=A", NULL, 0);
    CHECK_INT(r.status, 200);
    CHECK(r.post && r.drv && r.lease_taken);
    CHECK(fabsf(r.speed - 0.5f) < 1e-6f);

    r = drive_remote_command(&d, 2500, "k=23456789&s=1&t=0&q=1&c=B", NULL, 0);
    CHECK_INT(r.status, 409);
    CHECK(!r.post && !r.drv);

    r = drive_remote_status(&d, 2900, "k=23456789&c=A");
    CHECK(r.drv);
    r = drive_remote_status(&d, 2900, "k=23456789&c=B");
    CHECK(!r.drv);

    r = drive_remote_command(&d, 2999, "k=23456789&s=1&t=0&q=1&c=B", NULL, 0);
    CHECK_INT(r.status, 409);

    r = drive_remote_command(&d, 3001, "k=23456789&s=-0.5&t=0&q=1&c=B", NULL, 0);
    CHECK_INT(r.status, 200);
    CHECK(r.post && r.drv && r.lease_taken);

    r = drive_remote_command(&d, 3100, "k=23456789&s=1&t=0&q=9&c=A", NULL, 0);
    CHECK_INT(r.status, 409);

    drive_remote_t e;
    fresh(&e);
    (void)drive_remote_command(&e, 0, "k=23456789&s=0&t=0&q=1&c=A", NULL, 0);
    for (uint32_t t = 500; t <= 5000; t += 500) (void)drive_remote_status(&e, t, "k=23456789&c=A");
    CHECK_INT(drive_remote_command(&e, 5000, "k=23456789&s=0&t=0&q=1&c=B", NULL, 0).status, 200);

    fresh(&e);
    (void)drive_remote_command(&e, 0, "k=23456789&s=0&t=0&q=1&c=A", NULL, 0);
    CHECK(!drive_remote_expired(&e, 1999));
    CHECK(drive_remote_expired(&e, 2000));
    CHECK(!drive_remote_expired(&e, 2001));
    CHECK(!drive_remote_status(&e, 2001, "k=23456789&c=A").drv);
}

static void test_sequence(void)
{
    drive_remote_t d;
    fresh(&d);
    CHECK(drive_remote_command(&d, 0, "k=23456789&s=0.1&t=0&q=10&c=A", NULL, 0).post);
    drive_remote_result_t r = drive_remote_command(&d, 100, "k=23456789&s=0.9&t=0&q=10&c=A", NULL, 0);
    CHECK_INT(r.status, 200);
    CHECK(!r.post && r.drv);
    r = drive_remote_command(&d, 200, "k=23456789&s=0.9&t=0&q=3&c=A", NULL, 0);
    CHECK_INT(r.status, 200);
    CHECK(!r.post);
    r = drive_remote_command(&d, 300, "k=23456789&s=0.9&t=0&q=11&c=A", NULL, 0);
    CHECK(r.post);

    r = drive_remote_command(&d, 5000, "k=23456789&s=0.2&t=0&q=1&c=A", NULL, 0);
    CHECK(r.post && r.lease_taken);
    r = drive_remote_command(&d, 5100, "k=23456789&s=0.2&t=0&q=1&c=A", NULL, 0);
    CHECK(!r.post);

    fresh(&d);
    CHECK(drive_remote_command(&d, 0, "k=23456789&s=0.2&t=0&q=50&c=A", NULL, 0).post);
    CHECK(drive_remote_command(&d, 3000, "k=23456789&s=0.2&t=0&q=1&c=B", NULL, 0).post);
}

static void test_actions(void)
{
    drive_remote_t d;
    fresh(&d);
    drive_remote_result_t r =
        drive_remote_command(&d, 0, "k=23456789&s=0&t=0&q=1&c=A&a=spin", k_actions, 2);
    CHECK_INT(r.status, 200);
    CHECK_INT(r.action, 1);
    r = drive_remote_command(&d, 10, "k=23456789&s=0&t=0&q=1&c=A&a=spin", k_actions, 2);
    CHECK_INT(r.action, -1);
    r = drive_remote_command(&d, 20, "k=23456789&s=0&t=0&q=2&c=A&a=r90", k_actions, 2);
    CHECK_INT(r.action, 0);
    r = drive_remote_command(&d, 30, "k=23456789&s=0&t=0&q=3&c=A&a=flip", k_actions, 2);
    CHECK_INT(r.status, 400);
    CHECK(!r.post);
    CHECK_INT(r.action, -1);
    r = drive_remote_command(&d, 40, "k=23456789&s=0&t=0&q=4&c=A", k_actions, 2);
    CHECK_INT(r.action, -1);

    char json[64];
    CHECK_INT(drive_remote_actions_json(k_actions, 2, json, sizeof(json)), 26);
    CHECK_STR(json, "{\"actions\":[\"r90\",\"spin\"]}");
    CHECK_INT(drive_remote_actions_json(k_actions, 2, json, 10), -1);
}

static void test_end(void)
{
    drive_remote_t d;
    fresh(&d);
    CHECK(drive_remote_command(&d, 0, "k=23456789&s=0.7&t=0&q=1&c=A", NULL, 0).post);
    drive_remote_result_t r = drive_remote_end(&d);
    CHECK(r.post);
    CHECK(r.speed == 0.0f && r.turn == 0.0f);
    CHECK(!drive_remote_status(&d, 10, "k=23456789&c=A").drv);
    CHECK(!drive_remote_expired(&d, 5000));
    CHECK(drive_remote_command(&d, 20, "k=23456789&s=0&t=0&q=1&c=B", NULL, 0).lease_taken);
}

int main(void)
{
    test_parse();
    test_token();
    test_lockout();
    test_lease();
    test_sequence();
    test_actions();
    test_end();
    return t_report("test_drive_remote");
}
