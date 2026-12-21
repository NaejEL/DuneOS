/*
 * The cell size of tetris's well on each board's screen and heap pool (apps/user/tetris/tetris_well.h).
 */
#include "tetris_well.h"
#include "tassert.h"

/* What a pool has left once game_open has taken its contexts: the manifest's 20480 B (CardPuter,
 * M5 Core) or 32768 B from PSRAM (T-Embed), less about 3 KiB. */
#define POOL_20K  17400
#define POOL_32K  29600

static void test_cardputer_240x135_keeps_the_6_px_cell(void)
{
    CHECK_INT(tetris_cell_for_screen(240, 135), 6);
    CHECK_INT(tetris_well_cell(240, 135, POOL_20K), 6);
}

static void test_tembed_320x170_keeps_the_8_px_cell_from_psram(void)
{
    CHECK_INT(tetris_cell_for_screen(320, 170), 8);
    CHECK_INT(tetris_well_cell(320, 170, POOL_32K), 8);
}

static void test_m5_core_320x240_shrinks_until_the_well_fits_the_pool(void)
{
    CHECK_INT(tetris_cell_for_screen(320, 240), 11);
    CHECK(tetris_cell_bytes(11) > 20480);
    int cell = tetris_well_cell(320, 240, POOL_20K);
    CHECK_INT(cell, 6);
    CHECK(tetris_cell_bytes(cell) + TETRIS_POOL_RESERVE <= POOL_20K);
    CHECK(tetris_cell_bytes(cell + 1) + TETRIS_POOL_RESERVE > POOL_20K);
}

static void test_a_bigger_pool_gives_the_m5_a_bigger_cell(void)
{
    CHECK_INT(tetris_well_cell(320, 240, POOL_32K), 8);
}

static void test_every_board_fits_its_pool(void)
{
    static const struct { int w, h, pool; } boards[] = {
        { 240, 135, POOL_20K }, { 320, 170, POOL_32K }, { 320, 240, POOL_20K },
        { 320, 240, POOL_32K }, { 480, 800, POOL_32K },
    };
    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        int cell = tetris_well_cell(boards[i].w, boards[i].h, boards[i].pool);
        CHECK(cell >= TETRIS_CELL_MIN);
        CHECK(cell == TETRIS_CELL_MIN ||
              tetris_cell_bytes(cell) + TETRIS_POOL_RESERVE <= boards[i].pool);
    }
}

static void test_unknown_pool_keeps_the_screen_cell(void)
{
    CHECK_INT(tetris_well_cell(320, 240, 0), 11);
}

int main(void)
{
    test_cardputer_240x135_keeps_the_6_px_cell();
    test_tembed_320x170_keeps_the_8_px_cell_from_psram();
    test_m5_core_320x240_shrinks_until_the_well_fits_the_pool();
    test_a_bigger_pool_gives_the_m5_a_bigger_cell();
    test_every_board_fits_its_pool();
    test_unknown_pool_keeps_the_screen_cell();
    return t_report("test_tetris_well");
}
