# nanosvg (rasterizer subset)

Vendored from https://github.com/memononen/nanosvg, licence zlib (`LICENSE.txt`).

Upstream commit: `239e102ec2c691f2902e20ace2ed36ee4a35cfe6` (master, 2026-07-09).
Checked by diffing `nanosvgrast.h` at that commit and at the earlier `9da543e` (2022-12-04)
against this file: the vendored `nsvg__flattenCubicBez` flatness lines carry the
single-parenthesis form and the edge set-up rounds to nearest, both of which only master
has (`9da543e` has the double parentheses and `floorf`). The rest of the file is
rewritten, so the match rests on those two spots.

Both headers are ALTERED SOURCE and say so. Nothing here is a drop-in copy.

## `nanosvg.h`

Only the `NSVGpath` / `NSVGshape` / `NSVGimage` structs survive. Removed: the XML and
CSS parser, gradients, transforms, strokes (line cap, join, dash), units, and every
`<math.h>`, `<stdio.h>`, `<stdlib.h>` dependency.

- `NSVGshape.fillColor` is `0xAARRGGBB`; upstream packs `0xAABBGGRR`. Swapping R and B
  is a byte swap that gcc turns into a `__bswapsi2` call, which the loader cannot
  resolve.
- `NSVGarena` (bump allocator over a caller-owned buffer, with a high-water mark)
  replaces `malloc`/`free`.

## `nanosvgrast.h`

- Stroke rasterizer dropped (fill-only glyphs).
- Gradients and the per-pixel RGBA32 output dropped; `nsvgRasterize565` blends
  straight into an RGB565 buffer over what is already there.
- No `malloc`: `nsvgInitRasterizer(arena, maxEdges, maxWidth)` carves every work
  buffer from the arena. Upstream's growable edge/point/scanline buffers are fixed.
  An overflow makes `nsvgRasterize565` return -1.
- Single precision only: no `double`, no `pow`, `atan2f`, `acosf`, `sqrtf`, `fmodf`.
  The curve flattener uses a fixed tolerance in float.
- Float division goes through the `NSVG_DIVF` hook (`tools/iconproto/icon_math.h`
  `im_divf`, a Newton reciprocal) so no `__divsf3` import is needed on the target.
- `nsvgRasterizerPeaks` added, for the RAM measurement.
- `qsort` with `nsvg__cmpEdge` is replaced by `nsvg__sortEdges`, an in-place shell
  sort on `y0` (no libc `qsort` import, no recursion, no extra stack).
- The slope `dxdy` of an active edge is clamped to +-`NSVG__MAX_SLOPE` (524288.0f)
  before the fixed-point conversion; upstream has no bound, and a near-horizontal edge
  overflows the int `x` / `dx` fields. Upstream also divides plainly; here the division
  goes through `NSVG_DIVF`.
- The active-edge list is a fixed pool of `NSVG__MAX_ACTIVE` (32) entries plus a
  freelist, carved from the arena. Upstream allocates them from growable memory pages.
  When the pool is exhausted, insertion stops for that sub-scanline (the pending
  edges are retried on the next one) and `nsvgRasterize565` returns -1.
- The intermediate point list (`points`, `points2`, the corner/bevel flags) is gone:
  `nsvg__addPathPoint` emits an edge as each point arrives, the close point is added
  by `nsvg__flattenShape`, and a full edge buffer sets `overflow` instead of
  reallocating. `NSVG__SUBSAMPLES` (5), `NSVG__FIXSHIFT` (10), the flatness test and
  the `level > 10` recursion cap are unchanged.
- `nsvgRasterize565` refuses `w > maxWidth` with -1; upstream sized the scanline by
  `realloc`.
- Defence in depth: the document parser (`tools/iconproto/icon_svg.c`) refuses any
  point farther than one viewBox size outside the viewBox, so `scale * coordinate`
  stays small enough for the 10-bit fixed-point `x += dx` stepping not to overflow.
- Active-edge set-up (the `z->x` / `z->dx` lines) uses `nsvg__roundi`, an
  integer round-to-nearest without `floorf`/`roundf`. Upstream master calls
  `nsvg__roundf` (libm). `nsvg__roundi` also clamps its argument to +-2e9 (NaN included)
  before the float-to-int conversion, which is undefined for out-of-range values;
  upstream has no such guard. The parser additionally refuses a viewBox under 0.01 units,
  so the scale factor stays bounded.
- Paint order, the `isnan` guard in `nsvg__clampf` and the single-stop gradient fix of
  upstream master are absent: they belong to the dropped stroke and gradient code.
