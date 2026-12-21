# ADR 023 — App icon assets (freedesktop-style shared theme dir)

**Status:** Proposed · 2026-06-06

## Context

The launcher should show a per-app icon. The manifest already carries an
`icon:` string ([Phase 25.4](../../ROADMAP.md)), `appmeta_t` exposes it, the
`.dr` raster format + `duneos_image_load_dr()` decoder exist, and `dbt img
convert png→dr` ships. What is undecided is *where the icon image lives and how
it reaches the device*.

A built-in glyph atlas linked into the launcher (Flipper-style named glyphs) was
considered and **rejected**: app authors want to ship their own logo with their
app, and a fixed atlas can't carry third-party / side-loaded app art. The
constraint is that the `.dap` must **not** carry the icon inside the binary —
that would cost exec/data-pool budget ([[ADR-008]]) for a pixel blob the kernel
never needs, and bloat every binary.

## Decision (proposed)

Adopt the **freedesktop Icon Theme model**, mapped to DuneOS. The icon is a
*name* in the manifest; the *file* lives in a shared directory installed at
flash time; the launcher resolves name→file via a search path. The `.dap` never
embeds it.

| freedesktop | DuneOS |
| --- | --- |
| `Icon=foo` in the `.desktop` | `icon: foo` in `duneos.yaml` (already parsed) |
| `/usr/share/icons/hicolor/<sz>/apps/foo.png` | `/share/icons/foo.dr` |
| the package install step copies the icon there | `dbt system`/`flashimg` copies the app's icon into the sysbin image |
| XDG icon search path | launcher search order (below) |
| `hicolor` fallback theme | a few generic `.dr` icons shipped in the OS image |

### Concretely

- **Manifest:** `icon: <name>` — a name, not a path (matches freedesktop).
- **Source:** the app ships `icon.png` in its directory; `dbt build` renders it
  to `build/icon.dr` automatically (non-fatal if Pillow is absent — the icon is
  optional). A hand-authored `icon.dr` is also accepted. Standard size:
  **48×48 RGB565 (≈ 4.6 KB)** — one stored size; the launcher blits it 1:1 for
  the focused app and nearest-neighbour downscales it for side previews. Sizing
  the *layout* to the screen is [[ADR-024]] (board-driven responsive views).
- **Install (flashed apps):** when `dbt system`/`flashimg` assembled the sysbin
  LittleFS image, it copied each included app's icon to
  `/share/icons/<name>.dr` — the "package install drops icons into
  /usr/share/icons" step. Mirrors the existing `/etc/` verbatim-copy convention
  (Phase 25.5). *Superseded by the ASSETS-01 addendum below: per-app icons now
  go to the SD.*
- **Side-loaded apps (SD):** the `.dr` travels next to the `.dap`
  (`/sd/apps/foo.dap` + `/sd/apps/foo.dr`); `dbt deploy` copies it alongside.
  Ships the logo with the app without bloating the binary.
- **Launcher resolution (search path, first hit wins):**
  1. `<dap_dir>/<dapbase>.dr` (adjacent — covers side-loaded apps)
  2. `/sd/share/icons/<name>.dr`
  3. `/share/icons/<name>.dr`
  4. OS generic fallback `/share/icons/application.dr` (SD copy first — see the
     addendum)
  5. a drawn placeholder if even that is missing
- **OS fallback set:** the image ships a handful of generic `.dr` icons
  (`application.dr`, `folder.dr`, …) — freedesktop's `hicolor` fallback, as files
  not a linked atlas.

### Why this satisfies the constraints

- **Lean `.dap`:** the icon is a separate file decoded on demand into a small
  heap buffer by the launcher — zero exec/data-pool cost, no per-binary bloat.
- **Ship-with-app:** authors deliver their own logo (flashed → installed to the
  shared dir; side-loaded → adjacent on SD).
- **Linux-faithful** ([[ADR-019]]): name-based reference + shared theme dirs +
  search path is exactly the XDG model; knowledge and tooling transfer.

## Consequences

- `dbt` gains an icon-install step in the image builder (and `deploy` copies the
  adjacent `.dr` for SD apps). A small `dbt` change, no app-code change.
- The launcher gains icon resolution + `duneos_image_load_dr` + blit per row,
  with graceful fallback. Bounded work.
- Apps opt in by shipping `icon.png` (or `icon.dr`) + setting `icon:`; apps
  without one get the generic fallback — no breakage.
- Standard icon size fixed at 48×48 RGB565; multi-size theming (freedesktop's
  `<size>/` dirs) is deferred — one stored size, scaled at render, is enough.
- `dbt build` gains a non-fatal build-time `icon.png` → `build/icon.dr` step
  (`build_app_icon`), so devs never run `dbt img convert` by hand. **Done
  2026-06-06.**

## Addendum — flash minimal, icons on the SD (ASSETS-01, 2026-12-13)

Flash now holds only what the board needs to boot, so the install step above no
longer puts per-app icons in the sysbin. The search path is:

1. `<dap_dir>/<dapbase>.dr` (adjacent — unchanged)
2. `/sd/share/icons/<name>.dr`
3. `/share/icons/<name>.dr`
4. `/sd/share/icons/application.dr`
5. `/share/icons/application.dr`
6. a drawn placeholder (initials)

- **Flash keeps** `application.dr` and the 7 `cat_<slug>.dr` category icons
  (`assets/icons/*.png`, 48×48), so a card-less boot still shows the generic and
  category icons. Nothing else under `/share/icons`.
- **The SD carries the rest.** `dbt system deploy` writes the icon of each
  `apps_flash` app to `/sd/share/icons/<name>.dr` and the board's `etc/` images
  (the splash logo) to `/sd/etc/<same relative path>`, even for a profile with no
  `apps_sd`. SD apps keep their `.dr` next to the `.dap`.
- **Category icons** use the same SD-then-flash order with no generic fallback: a
  category with no `.dr` anywhere draws initials.
- The resolver is `ui_app_icon_path()` / `ui_theme_icon_path()` in
  `sdk/ui/ui_carousel.c`; the existence test is injectable so
  `tests/host/test_ui_icon_path.c` pins the order.
- Known limit: a stale SD icon for a flash app is not covered by the fallback
  chain — it wins over the flash copy.

## Addendum — SVG source, rendered once per theme and size (ICONS-02, 2026-12-15)

This supersedes the 48x48 PNG pipeline above and the ASSETS-01 search path: the
carousel no longer scales anything, `icon.png`, `icon.dr` and `cat_<slug>.dr` are gone.

- **Source.** The manifest field `icon_svg` (or an `icon.svg` beside `duneos.yaml`,
  which dbt embeds as that field; both at once is an error) is a restricted SVG:
  `path`, `circle` and `rect` only, at most 8 shapes and 2 KB, ASCII, a `viewBox`,
  and `fill` is a theme role (`cat`, `fg`, `accent`, `tile`, `border`), never RGB.
  `icon:` stays the cache file name (1 to 31 of `A-Za-z0-9_-`). The OS owns
  `assets/icons/application.svg`; the launcher owns the seven category sources in
  `apps/user/launcher/icons/`. The sources are Material Design Icons paths
  (Apache-2.0), listed in `NOTICE`.
- **Output.** `<root>/share/icons/<theme>/<size>/<name>.dr`, 8-byte header plus
  `size*size` RGB565, drawn in style B (tile, 2 px category-colour border, glyph in
  the category colour). Eleven themes (`sdk/ui/include/duneos/ui_themes_table.h`),
  `dune` the default. Sizes are the three carousel slots of the board, derived from
  its panel height by one rule (`ui_icon_sizes()` / `board_facts.icon_sizes()`):
  64/40/32 on the T-Embed, 56/36/28 on the CardPuter.
- **Who renders.** `dbt system deploy` and `dbt release` stage the whole cache on the
  PC with the renderer the device runs (`tools/iconproto`, built into the host binary
  `iconrender`). On the device the `iconcache` bin renders what is missing (an app
  added later), one icon at a time, into a temp file renamed over the target, and
  stops while the USB host owns the card. The launcher never contains the renderer;
  it starts `iconcache` once per boot and theme on a miss.
- **Lookup.** `ui_icon_path()`: `/sd/share/icons/<theme>/<size>/<name>.dr`, then
  `/share/icons/<theme>/<size>/<name>.dr`, then the `application` icon the same way,
  then a placeholder. Flash keeps only `dune/<size>/application.dr`.

## Cross-references

- [[ADR-019]] — Linux-faithful semantics (this is the XDG icon model).
- [[ADR-008]] — memory budget (why the icon stays out of the `.dap`).
- Phase 25.4 (`icon:` manifest field), 25.5 (`.dr` format, `/etc` verbatim-copy
  convention this install step mirrors).

## Addendum — MEM-01: background first, then handoff (2026-12-15)

The launcher still starts `iconcache` in its own slot on the first icon miss. If that
launch fails (the second task does not fit), the launcher hands off to `iconcache` with
`duneos_supervisor_chain` (ADR 031) and is relaunched when it exits, instead of leaving
the generic icons for the boot. The `/tmp/.iconcache` mark, written before the first
attempt, keeps this to one attempt per boot and theme, so a refused handoff cannot loop.
`iconcache` counts apps whose manifest it cannot read (`unreadable`) and exits non-zero
when any image failed or any app was unreadable; its heap pool is sized from its
buffers (26624 B) rather than the former 32768.

## Addendum — APP-DATA-01: the same search order for app data (2026-12-20)

Icons are one case of shared data under `share/`, looked up SD first, then flash. An app's own
files follow the same order in `share/<app>/`: [ADR 080](080-per-app-data-directories.md). The
icon pipelines and caches are unchanged.

## Addendum — ICONS-PACK-01: one pack per theme (2026-12-18)

A carousel move opened about 7.5 files on the card (about 18 ms each, 251 ms a move). `dbt
system deploy` and `dbt release` now also write `/sd/share/icons/<theme>/icons.pack`: every
image of the theme at every displayed size, the very bytes of the per-file `.dr`, behind a
sorted table of (name, size) entries (`sdk/image/include/duneos/icon_pack.h` is the one
definition, `tools/dbt/icons.py` reads its constants from it). The launcher looks an icon up in
the pack first (named, then the generic one), then in today's per-file chain, which stays for
what `iconcache` renders and for cards deployed before. A redraw opens the pack once and
seeks inside it; the table is searched in the file, nothing is kept in RAM.

A pack is valid when its magic, version and entry size are known, its length is the one it
declares, its table matches its check, names ascend and every image lies inside the file;
otherwise it is absent. The launcher checks all of that when it resolves an icon and the
light part (magic, version, entry size, length) when it draws one already resolved.
`iconcache` is unchanged: it neither reads nor writes packs, so an image it renders is a
per-file `.dr`, found after the pack misses. A pack is not edited on the device; the next
`dbt system deploy` rewrites it.

Cost: the pack reader adds about 1.2 KB to the launcher's code, so on the CardPuter the
launcher and `iconcache` no longer fit the exec pool together (S2a): the launcher hands off
to `iconcache` when icons are missing, as the MEM-01 addendum describes.
