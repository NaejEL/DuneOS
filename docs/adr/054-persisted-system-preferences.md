# ADR 054 — Persisted system preferences and the system theme

**Status:** Proposed · 2026-12-15 — accepted once SETTINGS-02's board runs (ROADMAP §6) are recorded.

## Context

Nothing a user chose in Settings survived a reboot, and every `sdk/ui` app started on `ui_theme_default()`, a navy palette that is none of the eleven themes ICONS-02 ships. The theme the icon cache is rendered for (`ui_icon_theme()`) was a per-process static, so the launcher, `iconcache` and `drview` could not agree on it. [027](027-ambient-system-state.md) is tmpfs-only by construction and [023](023-app-icon-assets.md) covers icon assets only, so neither holds a persisted choice. DATA-01 already gives apps `/data` (the `userdata` LittleFS partition) through `duneos_data_path()`, and PERM-01 its read-only twin ([046](046-fs-write-at-call-time.md)).

## Decision

**One file, `/data/settings/prefs`, of `key: value` lines, in libdune.** `duneos_pref_get(key, out, outsz)` and `duneos_pref_set(key, value)` (0 / -errno, [001](001-error-model.md)) sit next to `duneos_data_path` and need no kernel export. A key is 1-31 characters of `[a-z0-9_.]`, a value at most 63 bytes with no newline, the file at most 1024 B. A line outside the grammar is ignored on read and kept verbatim on rewrite, so a later pref with a different format survives an older writer.

**Atomic write.** `set` rewrites the whole file to `prefs.tmp` and `rename()`s it over `prefs`. A failure unlinks the temp file and leaves `prefs` intact. A `prefs.tmp` left by a power cut is never read and the next `set` overwrites it. There is no lock: a second writer would be last-writer-wins. Settings is the only writer today.

**Fallback without `/data`.** `get` resolves the path with `duneos_data_path_lookup()` and never creates a directory; `set` uses `duneos_data_path()`. Both return `-ENODEV` when `/data` is not mounted and write nothing anywhere, in particular never to the sysbin root. The save is refused and Settings says so ("Not saved: no /data"); the theme does not apply for the session only, because a choice that vanishes silently on reboot is worse than a refusal.

**The theme is the `theme` pref.** `sdk/ui` resolves it once per process: `ui_icon_theme()` returns the pref when it names one of the eleven themes and `dune` otherwise (absent, unreadable, unknown). `ui_create()` starts on that theme's palette, and `ui_set_theme()` still overrides it per app. `ui_theme_save(name)` validates the name, calls `duneos_pref_set("theme", name)` and, on success only, makes it the process's theme. The launcher, `iconcache` and `drview` get the theme only through these two entry points; no app reads the prefs file. `ui_theme_default()` keeps its navy palette for apps that copy it.

**Permissions.** Reading needs FS_READ, which every `ui.c` app already declares. Saving needs FS_WRITE ([046](046-fs-write-at-call-time.md)): Settings gains it, and a pytest module fails any app that calls `duneos_pref_set` or `ui_theme_save` without it.

**Apps already running** keep the theme they resolved; they pick the new one at their next start. The launcher is not resident while Settings runs ([031](031-navigation-stack-handoff.md)), so it restarts on the new theme.

## Consequences

- Every app linking `$SDK/ui/ui.c` now also lists `$SDK/ui/ui_themes.c` and starts on `dune` (or the saved theme) instead of navy. Apps that mix literal colours with theme colours may read badly on a light theme; only the board runs show it.
- Each ui app pays about 660 B of `.rodata` for the palette table plus the prefs code, and a prefs read on the `ui_create()` path (one heap block of 1 KiB, no large stack local). Settings' SETTINGS-01 ceiling (`.text` at most `wifi.dap`) is retired; its `.bss` stays at most 1024 B and the sizes are recorded in the ROADMAP.
- The export table and `DUNEOS_ABI_VERSION` do not change.
- SETTINGS-07 added `input.encoder_invert` (`1` = inverted, anything else = the board's direction) and `input.long_ms` (decimal ms, 300-2000). Settings stores "board default" as an empty value, which every reader treats as absent; there is still no unset call. Every app linking `libinput_fd.c` therefore declares FS_READ (`tvbgone` gained it), gated by `test_input_pref_readers_need_fs_read.py`.
- SETTINGS-04 and 08 add keys to the same file.

## Alternatives rejected

- One file per key: several atomic renames and no single place to look.
- A `sdk/settings/libprefs.c`: every consumer would need the source in its manifest, while libdune is linked by all apps.
- A kernel-served prefs node: the kernel does not read prefs, and it would add an export for a file apps can already open.

## Addendum — the `wallpaper` key (SETTINGS-08)

The second pref. Its value is a **bare file name**, at most 63 bytes, with no `/` and no `..`, ending in `.dr` in any case (FAT answers 8.3 names in upper case, and the stored value is what `readdir` returned). The file is `/sd/share/wallpapers/<value>`: a name cannot point outside that directory and `/sd` stays out of the prefs file. An empty value, an absent key, a read error or an invalid name all mean no wallpaper.

`sdk/ui/ui_wallpaper.c` resolves it once per process (`ui_wallpaper_name()`, `ui_wallpaper_path()`) and `ui_wallpaper_save(name)` persists it (`NULL` or `""` clears it; `-EINVAL` for an invalid name; otherwise `duneos_pref_set()`'s result, the process's value unchanged on error). Settings is the only writer, and the pytest module that checks FS_WRITE knows the new entry point.

The launcher draws the wallpaper behind its carousel only, streamed one clipped row at a time through a stack buffer of `GFX_MAX_ROW_PX` pixels: no canvas and no `malloc`, because a full frame (64,800 B on the CardPuter, 108,800 B on the T-Embed) does not fit its 8 KiB pool. An image smaller than the screen is centred on `theme.bg`, a larger one is cropped. When the file is missing, malformed, wider than `GFX_MAX_ROW_PX` or short, the draw fills the rectangle with `theme.bg` and the launcher logs once and keeps the plain background for the rest of the process, so a removed card is not retried at every repaint. The title and status bars, the label band and the icons stay opaque in theme colours; `.dr` has no alpha.

`dbt system deploy` and `dbt release` stage `assets/wallpapers/*.png` as `<sd>/share/wallpapers/<stem>.dr`, scaled to cover and centre-cropped to the board's panel size. Wallpapers never go to flash. The export table and `DUNEOS_ABI_VERSION` do not change.

## Addendum — the wallpaper is decoded once where the heap holds it (TEMBED-UI-02)

This supersedes "the launcher never buffers a wallpaper" above, on boards that can afford it. Streaming opened the `.dr` and read it row by row on every repaint, and on the T-Embed the card shares the display's SPI bus: the first frame took 0.71-0.92 s with a wallpaper and 0.27 s without.

`ui_wallpaper_cache(ui)` makes one `malloc` of exactly `screen width x height x 2` bytes, at the launcher's start and never during a draw. The first draw decodes the file into it, centred where it sits on the screen, and every later draw copies the rows it repaints from RAM (`gfx_blit` per row) and fills what the picture does not cover with `theme.bg`. `ui_wallpaper_save()` marks the buffer stale: the next draw decodes the new file once, and `save(NULL)` leaves no cached pixel in use. A `.dr` larger than the screen or with a bad header falls back to the plain background with one negative errno, remembered so the card is not retried per frame.

Which way a board runs is decided by the allocation, not by a board fact: the T-Embed's launcher pool (`heap_size_psram`, 765,184 B, placed in PSRAM because it is above `DUNEOS_POOL_EXTERNAL_MIN`; it also holds the icon cache and a screen-sized back-buffer) holds the buffer; the CardPuter's 6,144 B pool (a 240x135 buffer is 64,800 B) refuses it and the draw keeps streaming, now only the rows of the repainted rectangles, with the picture's size read once instead of at every draw. The launcher logs the chosen mode once (`wallpaper: cached|streamed <B> B`). `test_wallpaper_streamed.py` now states this rule: the launcher streams unless the pixel caches are built (then it composes in a back-buffer and falls back to `GFX_MODE_STREAM`), `ui_wallpaper.c` keeps its streamed path, and the CardPuter pool stays smaller than its buffer. Settings links the same file and never calls `ui_wallpaper_cache()`, so it never pays for a buffer.

## Addendum — keys in use

| Key | Values | Written by | Read by |
| --- | --- | --- | --- |
| `theme` | one of the eleven system theme names | Settings → Theme | `sdk/ui` |
| `brightness` (SETTINGS-04, [056](056-backlight-brightness.md)) | decimal 10..100, nothing else | Settings → Brightness | `splash`, at boot, through `sdk/display/backlight.c` |
