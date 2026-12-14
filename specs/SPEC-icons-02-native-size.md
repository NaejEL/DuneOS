Status: PROPOSED
Blocking questions: none
Files scope: sdk/ui/**, sdk/display/**, apps/user/launcher/**, tools/dbt/builder.py, tools/dbt/img.py, tools/dbt/flashimg.py, tools/dbt/tests/**, tests/host/**, assets/icons/**, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — ICONS-02: icons drawn at their native size, never resampled twice

## Context

The owner finds the launcher icons ugly on the T-Embed (320x170) and the CardPuter (240x135). The cause is the pipeline, not the artwork.

1. **Build time.** The sources in `assets/icons/*.png` are 64x64. dbt downsamples them to `ICON_SIZE = (48, 48)` (`tools/dbt/builder.py:72`, `flashimg.py:732`) with `Image.LANCZOS` (`img.py:65`). A 0.75 ratio blurs thin strokes.
2. **Draw time.** The carousel (`sdk/ui/ui_carousel.c`, `blit_scaled`) scales that 48x48 image with nearest-neighbour:
   - the focused icon goes to `clampi(h*52/100, 40, 64)`, which is **64 on the T-Embed**, an upscale of 1.33 that doubles every third pixel;
   - the side icons go to 66% and 44% of that size, a nearest downscale that drops pixels and breaks strokes.

A simulation of both stages next to a single-resample render showed the difference clearly. The artwork is kept as is.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- **Icons are stored at the size the focused icon is drawn.**
  - `ICON_SIZE` becomes 64x64, the source size, so a 64x64 source is converted without any resampling (no resize call at all).
  - A source of another size is still accepted and resampled **once**, with LANCZOS. dbt prints one warning naming the file.
  - Apply this to app icons (`builder.py`) and to the default and category icons (`flashimg.py` `_install_default_icons`).
- **The carousel never upscales and never nearest-downscales.**
  - When the target size equals the image size, blit rows 1:1.
  - When the target is smaller, use an area-average (box) filter: each output pixel is the mean of the source pixels it covers, computed per RGB565 channel. Fixed-point integer math only, no float, no heap allocation beyond what `blit_scaled` uses today, and a bounded stack.
  - When the target is larger than the image, draw the image at its native size, centred.
  - The focused icon's size is capped at the image's native size, so a 64x64 icon on the T-Embed is drawn 1:1.
- **Pure scaling helper.** Put the scaling in a pure function (for example `ui_icon_scale_row` or a whole-image helper) and test it on the host under `tests/host`:
  - identity at the same size;
  - box average on a known pattern;
  - no upscale.
- **Flash budget.** A 64x64 RGB565 `.dr` is about 8 KB, against 4.6 KB today, and the flash holds `application.dr` plus 7 `cat_*.dr`. Confirm that every profile's sysbin still fits (`dbt system check` / `size`). Report the new sizes in the PR.
- **Docs.** Update the icon size where `docs/dev/**` or `docs/user/**` states 48x48, plus ADR 023 if it states it. Add a CHANGELOG `[Unreleased]` entry, and add the human visual check to ROADMAP §6 pending board runs ("ICONS-02 launcher icons crisp on T-Embed and CardPuter").

## Acceptance criteria

1. Building an app whose `icon.png` is 64x64 produces a 64x64 `.dr` whose pixels equal the RGB565 quantisation of the source, with no resampling (pytest, regenerated into `tmp_path`).
2. The default and category icons in the sysbin staging are 64x64.
3. The host test of the scaling helper passes:
   - identity is byte-exact;
   - the box average of a 2x2 block of known colours gives the expected value;
   - a target larger than the source returns the native size.
4. `ui_carousel.c` no longer contains a nearest-neighbour scale of icons, and the focused icon is never drawn larger than its image.
5. Every profile under `profiles/` still passes `dbt system check`.
6. `python3 tools/dbt.py test`, `make -C tests/host test` and `buildall` pass.

Delivered when: merged on main; the visual check is listed in ROADMAP §6.
