/*
 * SHOTS-01: the capture file format and the pure helpers drv_shot.c uses,
 * from the SHIPPED header.
 */
#include <stdint.h>
#include <string.h>

#include "duneos/shot_format.h"
#include "tassert.h"

int main(void)
{
    uint8_t h[SHOT_HEADER_SIZE];
    shot_header_encode(h, 320, 170, SHOT_FLAG_MIRROR);
    static const uint8_t want[SHOT_HEADER_SIZE] = {
        'D', 'S', 'H', 'T', 1, 1, 0, 0, 0x40, 0x01, 0xAA, 0x00, 0x01, 0x00, 0, 0,
    };
    CHECK(memcmp(h, want, sizeof(want)) == 0);
    shot_header_encode(h, 240, 135, 0);
    CHECK_INT(h[8], 240);
    CHECK_INT(h[10], 135);
    CHECK_INT(h[12], 0);

    CHECK(shot_stem_valid("launcher"));
    CHECK(shot_stem_valid("g_shell"));
    CHECK(shot_stem_valid("a-B_9"));
    CHECK(shot_stem_valid("123456789012345678901234"));
    CHECK(!shot_stem_valid("../x"));
    CHECK(!shot_stem_valid(""));
    CHECK(!shot_stem_valid("1234567890123456789012345"));
    CHECK(!shot_stem_valid("a b"));
    CHECK(!shot_stem_valid("a/b"));
    CHECK(!shot_stem_valid("a.b"));
    CHECK(!shot_stem_valid(NULL));

    uint32_t used[SHOT_USED_WORDS] = { 0 };
    CHECK_INT(shot_first_free(used), 1);
    shot_mark_name(used, "snake", "snake-1.shot");
    shot_mark_name(used, "snake", "snake-2.shot");
    shot_mark_name(used, "snake", "snake-4.shot");
    shot_mark_name(used, "snake", "tetris-3.shot");
    shot_mark_name(used, "snake", "snake-3.png");
    shot_mark_name(used, "snake", "snake-03.shot");
    shot_mark_name(used, "snake", "snake-2-3.shot");
    shot_mark_name(used, "snake", ".mirror");
    CHECK_INT(shot_first_free(used), 3);
    shot_mark_name(used, "snake", "snake-3.shot");
    CHECK_INT(shot_first_free(used), 5);

    uint32_t mixed[SHOT_USED_WORDS] = { 0 };
    shot_mark_name(mixed, "Snake", "snake-1.shot");
    shot_mark_name(mixed, "snake", "SNAKE-2.SHOT");
    shot_mark_name(mixed, "SNAKE", "Snake-3.Shot");
    CHECK_INT(shot_first_free(mixed), 4);
    shot_mark_name(mixed, "snake", "snak-4.shot");
    CHECK_INT(shot_first_free(mixed), 4);

    char field[SHOT_STEM_MAX + 1];
    memset(field, 'a', sizeof(field));
    CHECK(!shot_stem_field_valid(field));
    field[SHOT_STEM_MAX] = '\0';
    CHECK(shot_stem_field_valid(field));
    memcpy(field, "snake", 6);
    CHECK(shot_stem_field_valid(field));

    uint32_t full[SHOT_USED_WORDS];
    memset(full, 0xFF, sizeof(full));
    CHECK_INT(shot_first_free(full), 0);

    char name[40];
    shot_format_name(name, sizeof(name), "snake", 12);
    CHECK_STR(name, "snake-12.shot");
    shot_format_name(name, sizeof(name), "g_shell", 1);
    CHECK_STR(name, "g_shell-1.shot");
    shot_format_name(name, 8, "snake", 1);
    CHECK_STR(name, "");

    CHECK_INT(shot_pixel_offset(320, 0, 0), 16);
    CHECK_INT(shot_pixel_offset(320, 5, 2), 16 + (2 * 320 + 5) * 2);
    CHECK_INT(shot_pixel_offset(240, 239, 134), 16 + (134 * 240 + 239) * 2);

    CHECK(!shot_quiet_done(0, 0));
    CHECK(!shot_quiet_done(SHOT_QUIET_MS - 1, 100));
    CHECK(shot_quiet_done(SHOT_QUIET_MS, 100));
    CHECK(shot_quiet_done(0, SHOT_QUIET_MAX_MS));
    CHECK(!shot_quiet_done(10, SHOT_QUIET_MAX_MS - 1));

    CHECK_INT(shot_arm_action(0, 0), SHOT_ARM_OPEN);
    CHECK_INT(shot_arm_action(1, 0), SHOT_ARM_RESET);
    CHECK_INT(shot_arm_action(0, 1), SHOT_ARM_NOOP);
    CHECK_INT(shot_arm_action(1, 1), SHOT_ARM_NOOP);

    uint32_t off, n;
    shot_mirror_run(240, 0, 10, 240, 0, 480 * 3, &off, &n);
    CHECK_INT(off, 16 + 10 * 480);
    CHECK_INT(n, 480 * 3);
    shot_mirror_run(240, 0, 10, 240, 480, 960, &off, &n);
    CHECK_INT(off, 16 + 11 * 480);
    CHECK_INT(n, 960);
    shot_mirror_run(240, 20, 5, 8, 0, 128, &off, &n);
    CHECK_INT(off, 16 + (5 * 240 + 20) * 2);
    CHECK_INT(n, 16);
    shot_mirror_run(240, 20, 5, 8, 16, 112, &off, &n);
    CHECK_INT(off, 16 + (6 * 240 + 20) * 2);
    CHECK_INT(n, 16);
    shot_mirror_run(240, 20, 5, 8, 8, 4, &off, &n);
    CHECK_INT(off, 16 + (5 * 240 + 24) * 2);
    CHECK_INT(n, 4);

    return t_report("test_shot");
}
