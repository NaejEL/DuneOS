#pragma once

/*
 * The cell size of tetris's play field. The well is one offscreen RGB565 canvas of
 * COLS*cell x ROWS*cell pixels allocated from the app's heap pool, so the cell is the largest the
 * screen allows whose canvas also fits what the pool has left. Header-only: tests/host compiles it.
 */

#define TETRIS_COLS      10
#define TETRIS_ROWS      20
#define TETRIS_BAR       10
#define TETRIS_CELL_MIN  4
/* The canvas context, the allocator's per-block overhead and some slack. */
#define TETRIS_POOL_RESERVE 1024

static inline int tetris_cell_for_screen(int w, int h)
{
    int cell = (h - TETRIS_BAR) / TETRIS_ROWS;
    if (cell * TETRIS_COLS > w) cell = w / TETRIS_COLS;
    return cell;
}

static inline int tetris_cell_bytes(int cell)
{
    return TETRIS_COLS * cell * TETRIS_ROWS * cell * 2;
}

/* `pool_free` is what the heap pool has left, 0 when it is not known (the screen's cell stands and
 * the caller shrinks it on an allocation failure). */
static inline int tetris_well_cell(int w, int h, int pool_free)
{
    int cell = tetris_cell_for_screen(w, h);
    if (pool_free <= 0) return cell;
    while (cell > TETRIS_CELL_MIN && tetris_cell_bytes(cell) + TETRIS_POOL_RESERVE > pool_free) cell--;
    return cell;
}
