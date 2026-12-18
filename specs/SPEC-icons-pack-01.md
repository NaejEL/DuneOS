Status: APPROVED (orchestrator, 2026-12-18, owner-delegated defaults; Q1 amended)
Blocking questions: none
Files scope: sdk/image/**, sdk/ui/ui_carousel.c, sdk/ui/ui_icon_cache.c, sdk/ui/include/duneos/ui_carousel.h, sdk/ui/include/duneos/ui_icon_cache.h, apps/user/launcher/**, apps/user/launcher_core/**, apps/system/iconcache/**, tools/iconproto/icon_dr.h, tools/dbt/icons.py, tools/dbt/flashimg.py, tools/dbt/tests/test_icon_pack*.py, tools/dbt/tests/test_launcher_category_icons.py, tests/host/Makefile, tests/host/test_icon_pack*.c, tests/host/test_iconcache_scan.c, tests/host/test_ui_icon_path.c, tests/host/test_ui_carousel_dirty.c, tests/host/test_ui_icon_cache.c, docs/adr/023-app-icon-assets.md, docs/dev/sdk/ui-toolkit.md, docs/dev/sdk/graphics.md, docs/dev/dbt/system-images.md, docs/dev/release.md, docs/user/the-launcher.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-icons-pack-01.md
Delivered when: the board runs of AC15 (CardPuter) and AC16 (T-Embed) pass on the branch before merge, with the `frame:` lines of `/sd/log/launcher.log` from `main` and from the branch pasted into the PR.

# SPEC — ICONS-PACK-01: one icon pack per theme and size on the SD

## Re-scope (owner, 2026-12-18) — supersedes the per-size pack and the device writer

First implementation, as specified (one pack per theme and size, written by dbt and by
`iconcache`): `dbt system size --profile cardputer-full` S2a (launcher + iconcache) needed
65916 B of 61440 B, 4476 B short (main: 61384 B, 56 B spare). Launcher .text +1396 B,
iconcache .text +3136 B, drview .text +88 B. A redraw also spans three slot sizes, so one
pack per size cannot open "once". The owner re-scoped:

- ONE pack per theme with every displayed size in it: `/sd/share/icons/<theme>/icons.pack`,
  entries keyed by (name, size), sorted by name then size. A redraw opens it once.
- Written by dbt only (deploy, release, MTP). dbt keeps writing the per-file `.dr` too
  (Q3: both). `iconcache` is UNCHANGED: it checks and writes per-file `.dr` as before.
  Dropped: the on-device writer, the leftover-tmp recovery, AC5 and AC7b. AC7 is Python
  writer <-> C reader compatibility only.
- Launcher resolution: pack first, then today's per-file chain (so iconcache output shows).
- drview does not grow (AC14): `ui_carousel.c` names no pack symbol; the launcher installs
  the pack reader through `ui_carousel_t.blit_fn` and passes `icon_pack_has` to the resolver.
- The pack's end of a draw (`icon_pack_end()`) is the launcher's, not the carousel's: a hook
  call at the end of every draw cost drview 20 B.
- RAM: launcher .data + .bss not above main (AC10). Exec growth is minimised and offset in
  the launcher and SDK it links; if S2a still does not fit, that is accepted: the launcher
  hands off to iconcache when icons are missing. Measured result is in the PR. AC15(e)
  (power removal during the writer) is dropped with the writer.
- Format: header 20 B (magic, version, entry size, count, reserved, total length, FNV-1a
  check), entries of 40 B (name[32], u16 size, u16 reserved, u32 offset). The header
  `sdk/image/include/duneos/icon_pack.h` is the one definition.
- Validation: a resolving open checks everything (once per frame at most, since the pack is
  kept open for the draw); a draw of an already resolved icon checks magic, version, entry
  size and file length only. This costs no resident table or per-pack memo.


## Context

Measured on the CardPuter (2026-12-18, after the bench-bugs speed-up merged as PR #240): one carousel move opens about 7.5 files on the SD, failed lookups included; a hit costs ~18 ms, a miss ~21 ms; a move takes ~251 ms, of which ~140 ms is opens.

Today (read the code on current origin/main, which includes PR #240):
- Path resolution (`sdk/ui/ui_carousel.c`, `ui_icon_path_cached` / `resolve_src`): `/sd/share/icons/<theme>/<size>/<name>.dr`, then `/share/icons/<theme>/<size>/<name>.dr`, then the generic `application` icon (SD theme, flash theme, flash default `dune`). Each probe is an open+close (`file_exists`, counted in `s_file_opens`). The launcher memoises one byte per (item, size) in `s_icon_src` / `s_cat_src` (which candidate answered, plus `CACHE_MISSED` 0x80), reset by `icon_cache_reset()` when iconcache finishes or the theme changes.
- Drawing (`draw_at`): without a pixel cache (CardPuter, `UI_NO_PIXEL_CACHES`) each visible slot (up to 5) opens and streams its `.dr` every frame through `duneos_image_blit_dr*` (`sdk/image/libimage.c`), which since PR #240 borrows a 4 KiB heap block (`DR_READ_BLOCK`) for the call and reads whole rows. With a pixel cache (T-Embed, PSRAM) `ui_icon_cache_get()` opens once per miss; the idle warm-up (`warm_step`) fills the cache.
- Writers: `tools/dbt/icons.py` `render_cache()` writes one `.dr` per theme × displayed size × icon, called from `flashimg.stage_sd_assets()` inside `stage_sd_tree()` (shared by `dbt system deploy` — directory or MTP, `sdtarget.py` — and `dbt release`). `apps/system/iconcache` renders only what the card lacks into `<path>.tmp` then renames; stops at the first EBUSY/EIO; pure logic in `iconcache_scan.c` (`tests/host/test_iconcache_scan.c`); manifest `heap_size: 28672` (4094 B slack), `stack_size: 10240`.
- `.dr` format 1: 8-byte header then `size` rows of `size`×2 + (size+1)/2 bytes — every image of one size has the same length.
- Flash keeps only `/share/icons/dune/<size>/application.dr` (ASSETS-01); iconcache reads the board's sizes from that directory.
- FAT `rename` (`vfs_fat.c` `fat_rename` → `f_rename`) refuses an existing destination. MTP replace = delete then send; the deploy manifest `.dbt-deploy.json` skips unchanged files.
- `dbt system size`: S1 boot, S2a launcher + iconcache (non-gating, exec pool), S2b handoff. CardPuter S2a has 56 B of exec pool to spare after PR #240.
- RAM is the priority; apps statically linked; flash minimal; `drview` also links `ui_carousel.c`.

## Scope

1. Pack format: `/sd/share/icons/<theme>/<size>/icons.pack` = header, fixed-size entries sorted by name, then each entry's `.dr` bytes (exactly today's per-file bytes). Defined once in one C header under `sdk/` included by the device reader and writer; the Python writer reads its constants from that header (as `icons.py` reads `UI_THEMES_VERSION`). Header: magic, format version, entry size, entry count, icon size px, total file length, integrity check over header + entry table. Entry: name (`IC_NAME_LEN` bound), data offset.
2. Reader (SDK, linked only by apps that use it): opens the pack once per redraw, binary-searches names in the file (no resident table), blits each icon through the existing streamed blit extended to start at an offset of an already-open fd (reusing the PR #240 borrowed 4 KiB block; no new buffer), closes the pack at end of frame. The T-Embed pixel-cache miss path and warm-up read from the pack the same way.
3. Resolution order: SD pack of the active theme/size (named), then today's per-file chain unchanged (SD named, flash named, then generic from SD pack, SD file, flash theme, flash default). The existing memo byte records the source; `CACHE_MISSED` meaning unchanged.
4. Validity: a pack failing any of — magic, version, entry size, icon size = its directory, file length = declared, header/table check, entries strictly ascending, every offset + `.dr` length inside the file — is absent. A miss in a valid pack falls through to the per-file chain.
5. dbt writer: `stage_sd_tree()` writes one pack per theme × displayed size for both deploy and release (MTP, directory, zip). Packs only, no per-file `.dr` (Q3).
6. iconcache writer: an image is missing when neither a valid pack nor a per-file `.dr` has it. iconcache rebuilds the pack of each (theme, size) it rendered into from: old valid pack entries ∪ its renders ∪ per-file `.dr` of that directory not in the old pack (Q4). Writes `icons.pack.tmp`, then unlink `icons.pack` + rename (Q2); on start validates a leftover `.tmp` (rename if valid, else delete). A power loss never leaves a truncated file named `icons.pack`. EBUSY/EIO stop rule kept.
7. Theme switch: drops memo and pixel cache as today, opens that theme's pack; with none, per-file chain then generic, iconcache triggered once (`lc_iconcache_miss`) and writes that theme's pack.
8. Docs: ADR 023 addendum (format, resolution order, atomicity), `docs/dev/sdk/ui-toolkit.md`, `docs/dev/dbt/system-images.md`, `docs/user/the-launcher.md` (no ticket IDs), ROADMAP, CHANGELOG.

## Acceptance criteria

- [ ] AC1 — Format defined once: one C header under `sdk/` defines magic, version, layout; iconcache and the reader include it. `tools/dbt/tests/test_icon_pack.py` asserts `icons.py` takes magic, version, entry size from that header (edits a copy in `tmp_path` to change the version and checks the writer follows).
- [ ] AC2 — Host reader test `tests/host/test_icon_pack.c` (in the Makefile list, `make -C tests/host test` passes), packs built by a test fixture: (a) every entry of 1-, 2-, 45-entry packs found at the right offset; absent names before/between/after → not found; (b) each defect refused (bad magic, unknown version, wrong entry size, icon size ≠ directory, file shorter/longer than declared, table check mismatch, unsorted, offset+length past EOF) and behaves as absent; (c) blitting an entry produces exactly the gfx row calls the standalone-file blit produces for the same `.dr`.
- [ ] AC3 — One open per redraw (host, `test_ui_icon_path.c` or `test_ui_carousel_dirty.c`): with a valid pack holding every visible icon, one move-and-redraw of a 5-slot carousel opens exactly 1 file (`ui_carousel_file_opens()` delta == 1), closed before draw returns; with no pack, exactly what main opens (pinned).
- [ ] AC4 — Resolution order (host, `test_ui_icon_path.c`): pack wins over per-file; absent from valid pack but SD file present → file, `missed == false`; absent from both → generic (pack, SD file, flash theme, flash default), `missed == true`; invalid pack → exactly today's results for every pinned case.
- [ ] AC5 — Device writer host test: (a) old valid pack + N renders → valid, sorted, old ∪ new; (b) a write stopped at any byte offset (fake FS injected failure) leaves `icons.pack` either the old valid pack or absent, never partial; (c) a leftover `.tmp` at start does not change the result; (d) injected EBUSY/EIO stops the run, old pack untouched.
- [ ] AC6 — Python writer (`test_icon_pack.py`, `tmp_path` only): for a fake board with 2 themes × 3 sizes exactly one `icons.pack` per (theme, size), entries sorted, expected name set (built-ins + app icons), data at each offset byte-identical to the per-file renderer's `.dr`; a board with no display gets no pack.
- [ ] AC7 — Byte compatibility (`test_icon_pack_compat.py`): compile a small host program from the shipped reader and iconcache pack writer (as `renderer_binary()` builds `iconrender`); (a) the C reader validates a Python-written pack and finds every entry at the bytes Python wrote; (b) for the same inputs the C and Python writers produce byte-identical packs.
- [ ] AC8 — Every SD path carries packs: `stage_sd_tree()` stages them for deploy and release; a release zip built with injected steps contains `share/icons/<theme>/<size>/icons.pack` per theme × size; an MTP target with a fake backend sends the pack once and skips it on an unchanged second deploy; "icons.pack" fits `MTP_NAME_MAX`.
- [ ] AC9 — Flash unchanged: `render_flash_icons()` stages only `share/icons/dune/<size>/application.dr`, no pack (extend `test_launcher_category_icons.py` to forbid `icons.pack` in flash staging).
- [ ] AC10 — No resident RAM in the launcher: CardPuter `dbt info` launcher `.data` + `.bss` ≤ main; manifest heap values unchanged (6144 / 917504); the reader allocates nothing beyond the existing borrowed block (counting-malloc host test). PR pastes both `info` outputs.
- [ ] AC11 — iconcache memory: `heap_size: 28672`, `stack_size: 10240` unchanged; writer peak allocation (counting stub) fits the 4094 B slack.
- [ ] AC12 — Exec pool: `dbt system size` for `cardputer-full`, `cardputer-release`, `t-embed-release` shows no ✗ in S1/S2b, and every scenario that fits on main (including CardPuter S2a) still fits; growth offset inside the apps or the SDK code they link. PR pastes main vs branch.
- [ ] AC13 — `dbt system build --profile cardputer-release` and `t-embed-release` pass with the sysbin margin check.
- [ ] AC14 — `python3 tools/dbt.py test` passes; `buildall` builds launcher, iconcache, drview with no new warning; drview `.text` not larger than main (no pack reader linked).
- [ ] AC15 — CardPuter board run (`cardputer-full`, card deployed by the branch's `dbt system deploy`, default theme): (a) ≥ 20 moves in an app carousel and the category screen: every `frame:` line `sd_opens` ≤ 1 per frame, `avg_us` ≥ 30% below main on the same card; (b) delete one size's `icons.pack` and `/tmp/.iconcache`, `restart launcher`: icons still draw (fallback/generic), exactly one iconcache start, exit 0, pack back and valid; (c) install a new `.dap` with an `icon_svg` into `/sd/apps`, restart: generic icon, iconcache once, new icon in the pack; (d) switch to a theme with no pack: generic, then pack after iconcache exits; (e) (owner, batched) power removed during (b)'s iconcache run, then boot: launcher reaches its screen, no crash, no garbled icon, next run leaves a valid pack.
- [ ] AC16 — T-Embed board run (`t-embed-release`, `catppuccin-dark`): first frame and warm-up finish not slower than main; step back-and-forth `sd_opens` stays 0 after warm-up; warm-up opens the pack ≤ 1 per warm step; AC15 (b) and (d) pass here too.

## Out of scope

Kernel/loader/VFS/FAT changes (rename overwrite included); ABI unchanged. The `.dr` format and the SVG renderer. Flash content, wallpaper, splash logo, drview/files image viewing. bspgen-generated files, board.yaml, ram_budget.yaml values. Deleting per-file `.dr` from cards already deployed. Shared SDK libraries.

## Risks

No atomic replace on FAT (window with no pack; AC5b, AC15e). Interrupted MTP deploy can leave a truncated pack — length/table checks must refuse it; a corrupted data block draws a wrong icon until the next deploy (accepted, same as per-file today). Exec-pool margin ~56 B on CardPuter S2a. Binary-search cost (~6 small lseek+read per lookup; AC15a decides). Stack: an fd-offset blit adds a frame on the draw path (launcher `stack_size: 5552` is a floor; watch canary/watchpoint). Stale content: a pack entry outlives an app's icon change until the next deploy and takes precedence over a hand-dropped `.dr`. Test discipline (CLAUDE.md): tmp_path only, never read gitignored artefacts, never shell out to tools/dbt.py. USB MSC host owning the card: iconcache stops at first EBUSY/EIO without touching the pack.

## Decisions (former open questions)

- Q1 — Read through the existing borrowed 4 KiB block of `duneos_image_blit_dr*` (PR #240) with an fd + offset variant; no new buffer. On the T-Embed reuse the pixel-cache miss path.
- Q2 — Unlink `icons.pack` then rename `.tmp`; on start iconcache validates a leftover `.tmp` and renames it if valid, else deletes it. No kernel change.
- Q3 — dbt writes packs only; per-file `.dr` stays a read fallback for old cards and iconcache output.
- Q4 — iconcache folds existing per-file `.dr` into the pack it rebuilds and leaves the files on the card.
- Q5 — A removed app's entry stays until the next `dbt system deploy` rewrites the pack.
- Q6 — C and Python writers byte-identical (AC7b).
- Q7 — iconcache `heap_size` does not grow; the rebuild streams within the slack (offsets computable up front since one size = one length).
- Q8 — If exec growth cannot be fully offset, the delivery stops and reports (no S2a → handoff regression).
- Q9 — CardPuter `avg_us` ≥ 30% below main on the same card.
- Q10 — Full validity check once per pack per launcher run and after each `icon_cache_reset()`; later opens check magic, version, file length only.
- Q11 — drview keeps per-file resolution and links none of the reader.
