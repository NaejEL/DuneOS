# SPEC — SETTINGS-02: persisted preferences and the system-wide theme

Status: APPROVED
Blocking questions: none
Files scope: libdune/src/libdune_prefs.c, kernel/duneos_kernel/include/duneos/libdune.h, sdk/ui/**, apps/user/settings/**, apps/user/launcher/launcher.c, apps/user/launcher/duneos.yaml, apps/system/iconcache/iconcache.c, apps/system/iconcache/duneos.yaml, apps/user/drview/drview.c, apps/user/*/duneos.yaml, apps/system/*/duneos.yaml, tests/host/test_prefs.c, tests/host/test_ui_theme_pref.c, tests/host/test_ui_icon_path.c, tests/host/test_settings_model.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/**, .github/workflows/ci.yml, docs/adr/053-*.md, docs/adr/README.md, docs/dev/the-sdk.md, docs/dev/sdk/ui-toolkit.md, docs/user/the-launcher.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-settings-02-persisted-preferences-theme.md
Depends on: DATA-01 (`duneos_data_path`, merged), PERM-01 (`duneos_data_path_lookup`, merged), ICONS-02 (eleven palettes, icon cache, `iconcache`, PR #163 merged), SETTINGS-01 (Settings app, code merged)
Priority: 1
Delivered when: merged on green CI, plus the board runs listed in ROADMAP §6 "Pending board runs" on the CardPuter and on the T-Embed (cycle does not run them, LEG-37): (a) choose a non-default theme in Settings, and Settings re-themes at once; (b) back in the launcher, bars and carousel use the new palette, and icons come from `/sd/share/icons/<theme>/<size>/`, or `iconcache` renders the missing ones and the carousel repaints; (c) after a reboot the theme is still the chosen one; (d) on first boot after erasing `userdata`, the theme is `dune`; (e) no `alloc`/`ENOMEM`/stack canary in `klog` across (a)-(c).
Verified: factory-run-20261215-025022

## Context

- **`duneos_data_path()` already exists.** DATA-01 delivered it in `libdune/src/libdune_data.c:58`, declared at `libdune.h:223`. Its read-only twin is `duneos_data_path_lookup()` at `libdune_data.c:81` (PERM-01). Both return `-ENODEV` and create nothing when `/data` is not mounted, so nothing gets written to sysbin. The ROADMAP §4sexies line for SETTINGS-02 (`ROADMAP.md:1015`) predates DATA-01. What is left for SETTINGS-02 is the prefs format and its fallback.
- **What `/data` is.** A LittleFS mount of the `userdata` partition (`vfs.c:38-39`, `:168-195`). bspgen always emits that partition (`duneos-bspgen.py:1054-1070`), and no flashing flow touches it. The only way to lack it is an old partition table, or a failed mount. In that case `duneos_fs_info("/data")` returns `-ENODEV` (`vfs.c:87`).
- **Theme today.** `ui_create()` starts every app on `ui_theme_default()`, a navy palette that is none of the eleven (`ui.c:30-44`, `:66`). The eleven palettes are in `sdk/ui/include/duneos/ui_themes_table.h`, with `UI_THEME_DEFAULT "dune"` at `ui_themes.h:20`.
  - `ui_icon_theme()` / `ui_icon_theme_set()` keep a per-process static, initialised to `"dune"` (`ui_themes.c:34-45`). The header already says "The persisted choice is SETTINGS-02's" (`ui_themes.h:35-36`).
  - Only the launcher applies a palette (`launcher.c:440-445`).
  - Consumers of `ui_icon_theme()`: the carousel icon path (`ui_carousel.c:169-173`), the launcher's `iconcache` trigger and its per-theme mark `/tmp/.iconcache` (`launcher.c:199-243`), `iconcache` itself (`iconcache.c:246`), and `drview` (`drview.c:76,79`).
  - `iconcache` is started with no argument, so today it always renders `dune`.
- **Apps linking `$SDK/ui/ui.c`.** Sixteen manifests list it: audio_player, drview, files, g_shell, i2cscope, launcher, settings, snake, subghz_replay, test_requires_psram, tetris, waves, wifi and wifiscan, with snake and tetris also listing `libgame.c`. All declare FS_READ.
- **Settings.** `permissions: 805`, which has no FS_WRITE ("Settings never writes anywhere", `apps/user/settings/duneos.yaml:5-7`). Its panels are the `SM_*` enum in `settings_model.h:16-27`. ROADMAP records 8 B of `.text` headroom under SETTINGS-01 AC8, whose ceiling is `.text`+`.literal` ≤ `wifi.dap`.
- **Permissions at call time (ADR 046/047).** A reader needs FS_READ. `mkdir`, writing with `open` and `rename` need FS_WRITE.

## Scope

1. A system prefs file under `/data/settings/`, with a reader and a writer in libdune that sit on DATA-01's helpers. It needs no kernel export.
2. Without `/data`, the fallback is: reads report "absent", and writes are refused with an errno. Nothing is written anywhere.
3. The theme becomes the `theme` pref. sdk/ui resolves it once per process for `ui_create()` and for `ui_icon_theme()`, with `dune` when it is absent or invalid. A save entry point is used by Settings.
4. Settings gets a Theme panel that lists the eleven palettes and saves the choice. Its manifest gains FS_WRITE.
5. The launcher, `iconcache` and `drview` follow the persisted theme through sdk/ui. ICONS-02's miss-triggered `iconcache` behaviour stays as is.
6. Gates, docs, ADR, ROADMAP, CHANGELOG and the CLAUDE.md claims.

## Acceptance criteria

- [ ] AC1 — `libdune.h` declares, and `libdune/src/libdune_prefs.c` defines, `int duneos_pref_get(const char *key, char *out, size_t outsz)` and `int duneos_pref_set(const char *key, const char *value)`, both following ADR 001 (0 / -errno).
  - The file is `/data/settings/prefs`.
  - `get` resolves it with `duneos_data_path_lookup("settings", "prefs", …)` and never calls `mkdir`.
  - `set` resolves it with `duneos_data_path("settings", "prefs", …)`.
  - Verified by `tests/host/test_prefs.c`, which compiles the shipped source with `open`/`read`/`write`/`close`/`rename`/`unlink`/`mkdir`/`stat`/`duneos_fs_info` stubbed and records the paths each call receives.
- [ ] AC2 — Format and read, verified by `test_prefs`:
  - The file is text: one `key: value` per line. A key is 1-31 characters of `[a-z0-9_.]`.
  - The value runs from after `:` and any spaces to the end of the line. A trailing `\r` or space is stripped. The value is at most 63 bytes, and the whole file at most 1024 B.
  - The cases:
    - `get("theme")` on `"theme: nord-dark\n"` gives `"nord-dark"`.
    - A last line with no newline still counts.
    - `theme_x: a` does not match `theme`.
    - A missing key or a missing file gives `-ENOENT`.
    - An `out` too small gives `-ENAMETOOLONG` with `out` empty.
    - An invalid key gives `-EINVAL`.
    - A line that does not match the grammar is ignored.
- [ ] AC3 — Write, verified by `test_prefs`:
  - `set` replaces the value of an existing key in place. It keeps every other line, malformed ones included, in its order, and appends a new key at the end.
  - It writes the whole result to `/data/settings/prefs.tmp`, then calls `rename()` over `prefs`.
  - If `write`/`close`/`rename` fails, it returns that `-errno`, calls `unlink` on the temp file and leaves the original intact (no `open` of `prefs` for writing).
  - An invalid key, or a value with a newline or over 63 B, gives `-EINVAL`. A result over 1024 B gives `-EFBIG`. Neither writes anything.
- [ ] AC4 — Fallback without `/data`, verified by `test_prefs`: with the `duneos_fs_info` stub returning `-ENODEV`, `get` and `set` both return `-ENODEV`. Zero `open`, `mkdir` or `rename` calls are made.
- [ ] AC5 — Theme resolution, verified by `tests/host/test_ui_theme_pref.c`, which compiles the shipped `sdk/ui` sources with `duneos_pref_get` stubbed:
  - `ui_icon_theme()` returns the `theme` pref when it names one of the `UI_THEME_COUNT` themes.
  - For `-ENOENT`, `-ENODEV`, `-EIO`, an unknown name or an empty value, it returns `"dune"`.
  - The pref is read at most once per process (stub call count ≤ 1 across repeated calls).
  - The existing `test_ui_icon_path` cases still pass.
- [ ] AC6 — `ui_create()` initialises the theme to `ui_theme_from_def()` of the resolved theme (pref `nord-light` gives nord-light's `bg`/`fg`/`accent`; no pref gives `dune`'s). `ui_set_theme()` keeps overriding it per app. Verified by a case in `test_ui_theme_pref` that compiles the shipped `ui.c` with gfx stubbed.
- [ ] AC7 — sdk/ui exposes `int ui_theme_save(const char *name)`. Verified by `test_ui_theme_pref`:
  - An unknown name gives `-EINVAL` and makes no `duneos_pref_set` call.
  - A known name calls `duneos_pref_set("theme", name)`. On 0, `ui_icon_theme()` then returns `name`. On error, that errno is returned and `ui_icon_theme()` is unchanged.
- [ ] AC8 — Settings has a Theme panel. Verified by `test_settings_model`:
  - `SM_THEME` is visible for every capability snapshot, titled `"Theme"`, placed right after Display.
  - The panel lists the eleven names in `ui_theme_def_at()` order and marks the active one.
  - The pure model maps a save result to its status-bar text: `-ENODEV` gives `"Not saved: no /data"`, any other non-zero gives `"Not saved (<errno>)"`, and 0 gives `"Saved"`.
- [ ] AC9 — On VALIDATE, Settings calls `ui_theme_save()`. On success it re-themes its own `ui_t` before the next repaint. On failure, the theme stays and the AC8 text is shown. Verified by inspecting `settings.c` in review; runtime behaviour on the board (Delivered when (a)).
- [ ] AC10 — `apps/user/settings/duneos.yaml` declares FS_WRITE (`permissions: 869`), and its comment no longer says it never writes. `tools/dbt/tests/test_pref_writers_need_fs_write.py` fails any app under `apps/` whose sources call `duneos_pref_set` or `ui_theme_save` while its manifest lacks bit 64. It passes on the tree, and fails on a non-compliant app it constructs in `tmp_path` (LEG-38).
- [ ] AC11 — No file under `apps/` contains `/data/settings` or calls `duneos_pref_get("theme"`. The launcher, `iconcache` and `drview` get the theme only through `ui_icon_theme()`/`ui_create()`. Checked by the same pytest module.
- [ ] AC12 — Kernel export table and ABI unchanged. `git diff origin/main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/abi.h` is empty, and `dbt build`'s symbol check (`tools/dbt/symcheck.py`) passes for every app.
- [ ] AC13 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning. `python3 tools/dbt.py buildall` passes with `.duneos_board` set to `m5stack-cardputer` and again to `lilygo-t-embed-cc1101`, with no new warning in any app this spec touches. Every manifest listing `$SDK/ui/ui.c` lists whatever new sdk/ui source that file needs.
- [ ] AC14 — Memory:
  - `settings.dap` `.bss` ≤ 1024 B on both boards.
  - The new `.text`+`.literal`, `.rodata`, `.data` and `.bss` of `settings.dap` and `launcher.dap` on both boards are recorded in ROADMAP §4sexies.
  - No manifest's `stack_size` is lowered (launcher floor 5552, iconcache 10240).
- [ ] AC15 — `python3 tools/dbt.py test` green after commit (the tests read the git index). The new host binaries are in `tests/host/Makefile` `TESTS` and in `tests/host/.gitignore`. The count floor in `.github/workflows/ci.yml` is raised by exactly the number of new pytest cases, with its one-line note.
- [ ] AC16 — Docs, in the same change:
  - `docs/adr/054-*.md` (prefs file, fallback, theme as a system pref) is indexed in `docs/adr/README.md`.
  - `docs/dev/the-sdk.md` documents `duneos_pref_get/set`.
  - `docs/dev/sdk/ui-toolkit.md` documents the system theme, `ui_theme_save()` and the new `ui_create()` default.
  - `docs/user/the-launcher.md` says where the theme is changed and that icons for a new theme may appear after a moment.
  - `CHANGELOG.md` [Unreleased] carries an Added entry.
  - ROADMAP: SETTINGS-02 is `[~]` (code done, board runs open), and its text cites DATA-01 for `duneos_data_path`. The §6 "System-wide theme" item is updated, and the §6 "Pending board runs" table holds Delivered when (a)-(e) for both boards.
  - CLAUDE.md:
    - The ADR count is 54 / "000 to 053" wherever it appears; `grep -n '\*\*53\*\*' CLAUDE.md` gives no hit.
    - The milestone row no longer lists SETTINGS-02 or the theme as open.

## Out of scope

- `symbols.c`, `abi.h`, `DUNEOS_ABI_VERSION`: no export change. If a needed libc call is not exported, rewrite with what is exported (LOADER-01).
- Kernel and bspgen: `vfs.c`, partition tables, `board.yaml`, any generated file. The kernel does not read prefs.
- The SETTINGS-03..08 prefs (brightness, input, timezone, wallpaper). Only the `theme` key is defined here.
- Apps that draw without sdk/ui (gfx_demo, splash, radar…) and literal colours inside ui apps.
- New palettes, the icon renderer, `dbt` prerendering, and the `iconcache` trigger policy (ICONS-02 Q2 stays as answered).
- Live broadcast of a theme change to apps already running.
- `mkdocs.yml`: no new page.

## Risks

- **Visual change everywhere.** Every ui app moves from the old `ui_theme_default()` navy to `dune` at first boot. Light themes may make apps that mix literal colours with theme colours unreadable. Only the board runs reveal it.
- **Stack (LEG-37).** A prefs read on the `ui_create()` path adds frames to every ui app's main path, including the launcher, whose stack is a hand floor because stackusage cannot follow its indirect calls (ADR 029). Keep the read buffer small and out of the draw path, and run it on both boards before `main`.
- **Size and RAM.** Linking the eleven-row table into every ui app costs about 660 B of `.rodata`, plus the prefs code. Settings had 8 B of `.text` headroom under SETTINGS-01 AC8 (Q4). On the CardPuter (no PSRAM, 64 KB app arena) every byte counts.
- **Atomicity.** The safety of temp + `rename` relies on LittleFS rename being atomic. A `prefs.tmp` left by a power cut must be harmless: it is overwritten by the next `set` and never read. There is a single writer today (Settings); later writers race last-writer-wins.
- **Flash wear.** Writes happen only on a user save, so it is negligible.
- **Silent fallback.** A board with an old partition table always shows `dune`, and Settings must say why (AC8). It must never write to sysbin (AC4).
- **Hidden dependency in `ui.c`.** If `ui.c` starts depending on another sdk source, every manifest listing it must list that source too. `symcheck`/`buildall` on both boards is the net (AC13).
- **Index-reading tests.** Commit before running the gates.

## Open questions

- Q1 — Prefs layout: (a) one `/data/settings/prefs` file of `key: value` lines; (b) one file per key (`/data/settings/theme`).
  Default: (a). One atomic rewrite, one place for SETTINGS-04/07/08, and a grammar close to `/board.info`.
  Answer: (a). One atomic rewrite, one place for SETTINGS-04/07/08, and a grammar close to `/board.info`. (default applied automatically)
- Q2 — Home and names of the prefs API: (a) libdune `duneos_pref_get/set`; (b) a new `sdk/settings/libprefs.c`.
  Default: (a). libdune is linked by every app (libinput needs it for SETTINGS-07), and it sits next to `duneos_data_path`.
  Answer: (a). libdune is linked by every app (libinput needs it for SETTINGS-07), and it sits next to `duneos_data_path`. (default applied automatically)
- Q3 — What `ui_theme_default()` returns from now on: (a) its current navy palette, unchanged, with `ui_create()` no longer using it; (b) `dune`'s palette.
  Default: (a). No silent change for an app that copies it, and the doc table stays true; ui-toolkit.md says `ui_create()` starts on the system theme.
  Answer: (a). No silent change for an app that copies it, and the doc table stays true; ui-toolkit.md says `ui_create()` starts on the system theme. (default applied automatically)
- Q4 — SETTINGS-01 AC8 (`.text` ≤ `wifi.dap`) cannot hold with a new panel: (a) retire the ceiling for Settings and record the sizes; (b) keep it and trim elsewhere.
  Default: (a). Keep `.bss` ≤ 1024 B and record the sizes (AC14). The ceiling was a measurement convention, not a memory limit.
  Answer: (a). Keep `.bss` ≤ 1024 B and record the sizes (AC14). The ceiling was a measurement convention, not a memory limit. (default applied automatically)
- Q5 — Where to pick the theme: (a) a new "Theme" panel after Display; (b) a row inside the read-only Display panel.
  Default: (a). Display stays read-only, as SETTINGS-01 defined it.
  Answer: (a). Display stays read-only, as SETTINGS-01 defined it. (default applied automatically)
- Q6 — Apps already running when the theme changes: (a) they pick it up at their next start; (b) a live notification.
  Default: (a). The launcher is not resident during Settings (ADR 031 chain), so it restarts on the new theme anyway.
  Answer: (a). The launcher is not resident during Settings (ADR 031 chain), so it restarts on the new theme anyway. (default applied automatically)
- Q7 — Without `/data`: (a) the save is refused, the theme stays and the AC8 message is shown; (b) the theme applies for the session only.
  Default: (a). A choice that silently vanishes on reboot is worse than an explicit refusal.
  Answer: (a). A choice that silently vanishes on reboot is worse than an explicit refusal. (default applied automatically)
- Q8 — Lines that do not match the grammar: (a) preserved verbatim on rewrite, ignored on read; (b) dropped on rewrite.
  Default: (a). It is forward-compatible with keys a later SETTINGS item might format differently.
  Answer: (a). It is forward-compatible with keys a later SETTINGS item might format differently. (default applied automatically)
- Q9 — Design record: (a) a new ADR 053; (b) an addendum to ADR 023 (icons) or ADR 027 (ambient state).
  Default: (a). Persisted system prefs are a new contract: ADR 027 is tmpfs-only by construction, and ADR 023 covers icon assets only.
  Answer: (a). Persisted system prefs are a new contract: ADR 027 is tmpfs-only by construction, and ADR 023 covers icon assets only. (default applied automatically)
- Q10 — User docs: (a) a paragraph in `docs/user/the-launcher.md`; (b) a new `docs/user/settings.md` plus `mkdocs.yml`.
  Default: (a). SETTINGS-01 added no user page, and one paragraph covers the only user-visible pref.
  Answer: (a). SETTINGS-01 added no user page, and one paragraph covers the only user-visible pref. (default applied automatically)

## Measurements

Sizes, bytes, summed from the ELF section headers of the built `app.elf` (`.text*` +
`.literal*`, `.rodata*`, `.data*`, `.bss*`; the size tool is not available to the cycle), same
convention as SETTINGS-01 (SETTINGS-01's `.text` ceiling is retired for Settings, spec Q4;
`.bss` stays at most 1024 B: Settings is 64 B on both boards). `dbt buildall` (symcheck
included) passed on the T-Embed with no warning. `dbt system build --board m5stack-cardputer`
refuses unless `.duneos_board` already names that board, so the CardPuter figures come from
`build_single()` driven in-process with the CardPuter's `board.yaml` (same compiler, flags and
generated `_board.h` as the board's own build; no warning), then `buildall` rebuilt the T-Embed.
The Verifier built every app for the CardPuter that way: 69 built, 11 skipped for a missing
capability, 0 failed, 0 warnings, symcheck included.

| board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
| --- | --- | --- | --- | --- | --- |
| lilygo-t-embed-cc1101 | settings | 17990 | 3134 | 0 | 64 |
| lilygo-t-embed-cc1101 | launcher | 19664 | 3360 | 0 | 11872 |
| m5stack-cardputer | settings | 18734 | 3173 | 0 | 64 |
| m5stack-cardputer | launcher | 20408 | 3399 | 0 | 11872 |
