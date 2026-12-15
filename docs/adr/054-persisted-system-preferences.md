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
