# SPEC — LAUNCHER-SPEED-01: faster CardPuter carousel frames

Status: DELIVERED (board run 2026-12-19 on both boards, headless)

Why: a profile of the CardPuter carousel frame (spans in the launcher, libdisp, libst7789,
libimage, gfx; 20 moves per screen) put one frame at 195-255 ms with about 55 KB sent to the
panel, 11 ms on the wire at 40 MHz. The rest is per-transaction overhead: 28 window commands
per frame (one per glyph), 300 DC GPIO ioctls, a full-width status bar rewritten on every move,
and about 19 ms for each icon file opened.

## Delivered

- The launcher rewrites only the "n/N" field of its bottom bar on a move; the whole bar when
  the field changes width, on a screen change, and over a wallpaper. One byte of state.
- `gfx_text` renders up to four glyphs of a row into one run and blits it once: 28 windows per
  frame become about 7. 512 B of stack (was 128 B).
- Window commands were not chained: the spidev path is Linux-faithful (`cs_change` ignored,
  no per-transfer DC), so DC stays a GPIO ioctl, already toggled once per command and once per
  data phase. Caching CASET/RASET across calls is not safe with two apps sharing the panel.

## Finding (not changed)

Temporary counters in `vfs_fat.c` (via `--wrap=sdmmc_read_sectors`, not committed): opening
`/sd/share/icons/dune/56/<name>.dr` is 7 single-sector commands, 18.5-19.3 ms; a 256-byte read
is 1 command of about 3 ms (2.7 ms fixed per command), so the cost is the number of commands,
not the bytes. A 4 KiB read is one multi-sector command (0.9 ms per sector). An icon stored at
an offset that is not a multiple of 512 inside a pack costs 3 commands per block (partial first
sector, run, partial last), which is the likely reason a one-open-per-frame pack saved only
about 8 ms; aligning pack entries to 512 B is the proposed fix, in that work.

## Acceptance

1. A move on the apps screen is faster on the CardPuter (log `frame:` lines, same card).
2. `gfx_text` draws exactly what it drew (host test: runs equal glyph-by-glyph, every length
   1-18, newline, wrap).
3. Exec growth of every app that links `gfx_text` is listed in the PR; S1/S2a/S2b for
   `cardputer-full`, `cardputer-release`, `t-embed-release`.
4. `python3 tools/dbt.py test` passes.
5. T-Embed board run (LEG-37: the change reaches T-Embed apps).
