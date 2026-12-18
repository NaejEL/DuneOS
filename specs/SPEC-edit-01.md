# SPEC — EDIT-01: `edit`, a minimalist nano-style text editor

Status: APPROVED (owner delegated defaults, 2026-12-18)
Blocking questions: none
Files scope: apps/system/bin/edit/**, apps/user/files/files.c, apps/user/files/duneos.yaml, sdk/ui/ui_text_entry.c, sdk/ui/include/duneos/ui_text_entry.h, sdk/ui/ui_vkbd.c, sdk/ui/include/duneos/ui_vkbd.h, tests/host/test_ui_vkbd.c, tests/host/test_edit_buf.c, tests/host/test_edit_save.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/test_edit_ram_ceiling.py, profiles/cardputer-full/profile.yaml, profiles/t-embed-full/profile.yaml, docs/user/editing-text.md, docs/user/running-apps.md, docs/dev/sdk/ui-toolkit.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, specs/SPEC-edit-01.md
Delivered when: every host and pytest gate in the acceptance criteria passes and both builds are green, AND the headless board checks (AC19-AC21) and the human board checks (AC22-AC25) are recorded as passed on the M5Stack CardPuter and on the LilyGO T-Embed CC1101, with the measured `free` figures (AC20) written into the ROADMAP §6 "Pending board runs" row and, if they contradict them, into the constants of AC3.

## Context

- **The only record of the need** is `ROADMAP.md:491` (origin/main): "`edit` — a minimalist nano-style text editor. The one item with no other record anywhere. No app, no ADR, no spec, no backlog entry". It sits in the "Salvaged from the 2026 sprint note" list, whose rule still applies: no item adds an always-on daemon, because RAM is the binding constraint on the CardPuter (ADR 025). Nothing in the tree implements it. `apps/` has no `edit`, and rgkb has no note on the subject (index fresh, 0 notes match).
- **RAM (CardPuter, no PSRAM).** `boards/m5stack-cardputer/ram_budget.yaml` measures a 64 KiB app arena. It holds the 8 KiB captured pool and needs an 8 KiB margin. `internal_largest_at_kernel_ready` is 75776 B. A no-PSRAM board puts each app's data pool, heap pool and stack in the arena (`tools/dbt/rambudget.py` `_scenario_checks`). For comparison, `files` declares `heap_size: 8192` plus a static 4096 B peek buffer (`apps/user/files/files.c:36,61`). `tetris` needs a 20480 B pool and `radar` 12288 B. A full-screen back-buffer is 64800 B on a 240x135 panel and does not fit. That is why `files` and the CardPuter launcher use `GFX_MODE_STREAM` (`files.c` `app_main`, ADR 054 note). MEM-01 (CLAUDE.md) requires that a launch allocation sized from file content has a bound or a log line.
- **Input (ADR 042).** `sdk/input/libinput.c` `keyboard_intent()` maps the CardPuter keyboard as follows. Up/Down give PREV/NEXT. Left/Right give ALT_PREV/ALT_NEXT. Enter gives VALIDATE, Esc gives BACK, Backspace gives ERASE, and printable 0x20..0x7e gives TEXT with `ch`. Codes below 0x20 (Tab, Ctrl chords) give NONE, and a keyboard never yields MENU (`tools/dbt/input_map.py:49-52`). The T-Embed has a wheel (PREV/NEXT), a knob press (VALIDATE, long press = MENU, `boards/lilygo-t-embed-cc1101/board.yaml:262-270`) and a side key (BACK). It reaches TEXT/ERASE only through the on-screen keyboard. A VALIDATE double-click toggles the ALT latch unless the app sets `duneos_input_state_t.alt_latch_off` (`sdk/input/include/duneos/input.h`).
- **Existing widgets.** `sdk/ui/include/duneos/ui_text_entry.h` provides portable string entry: the line editor on a keyboard board, the vkbd (`ui_vkbd.h`, a pure state machine host-tested in `tests/host/test_ui_vkbd.c`) otherwise. `ui_text_entry_init` clears the buffer, and the vkbd only erases from the end. `sdk/ui/include/duneos/ui_action_menu.h` is the MENU verb list (pure, plus a `_draw.c`). `ui_pager` is read-only over a borrowed contiguous buffer. `ui.c` has the title bar, status bar, message and text primitives. `sdk/display/gfx.c` with `font8x8.h` uses 8x8 glyphs, so the screen is about 30 columns on the CardPuter and 40 on the T-Embed.
- **Arguments and placement.** A bare shell command resolves only `/bin/<cmd>.dap` and `/sd/bin/<cmd>.dap` (`apps/system/shell_core/shell_cmds.c:283-290` `bin_path`). `/sd/apps` is searched only by `run`. An app gets argv/cwd from `duneos_bin_args()` (`kernel/duneos_kernel/include/duneos/bin_args.h`), which needs FS_READ (enforced by `tools/dbt/tests/test_bin_args_need_fs_read.py`). dbt deploys `apps/system/bin/*` to `bin/` and everything else to `apps/` (`tools/dbt/manifest.py:185` `_is_bin_app`, `deploy.py:73`). The launcher also lists `/bin` and `/sd/bin`, but only apps that declare a display and do not declare `launchable: false` (`apps/user/launcher/launcher_model.c:243-262`).
- **Handoff from `files`.** ADR 031 `duneos_supervisor_chain()` (exported, `symbols.c:479`) frees the parent before the child loads. Its watch is depth-1, so the parent comes back with `restart: always` and must chain back home itself. `apps/user/settings/settings.c:686-711` (`relaunched_by_watch`, `leave`, `open_wifi`) is the in-tree pattern. Today `files` never launches anything. Its text viewer ignores VALIDATE (`files.c:343-353`, and `ui_pager_intent` handles only the two axis pairs). Its permissions are 805 (GPIO|SPI|FS_READ|INPUT|FB), with no FS_WRITE.
- **Permissions (ADR 046/047).** A write-mode `open`, `rename` and `unlink` need FS_WRITE at call time (`kernel/duneos_kernel/src/fs_perm.c:115-140`). `rename`/`unlink` are `SYM_P(..., DUNEOS_PERM_FS_WRITE)` (`symbols.c:361-362`), so the load-time check refuses an app without the bit.
- **Atomic replace differs per filesystem.** FatFS `f_rename` refuses an existing destination, and `FR_EXIST` maps to `-EEXIST` (`kernel/duneos_kernel/src/vfs/vfs_fat.c:368-380`, `vfs_fat_map.c:24`). LittleFS replaces the destination but answers `-EBUSY` when either path is open (`vfs_lfs.c:437-446`). The in-tree "write tmp then rename" users (`libdune/src/libdune_prefs.c:199-204` on `/data`, `apps/system/iconcache/iconcache.c:194-198`) never rename over an existing FAT file. On `/sd`, a plain `rename(tmp, path)` over an existing file therefore fails. LFN is on (`sdkconfig.defaults:36-38`).
- **Static linking.** The owner rules that apps stay statically linked: SDK sources are listed in the app's `duneos.yaml` `sources:` and compiled into the `.dap`, and no shared SDK library is used.

## Scope

1. **New app `edit`** at `apps/system/bin/edit/`: `duneos.yaml`, the UI unit and two pure units (names indicative, final names are the Builder's): a buffer/cursor/view model (`edit_buf.c/.h`) and an atomic-save routine over an injected filesystem seam (`edit_save.c/.h`, the same seam shape as `lm_fs_t` in `launcher_model.h`). Manifest:
   - `permissions: 869` (GPIO|SPI|FS_READ|FS_WRITE|INPUT|FB), `capabilities: [display]`, `launchable: false`, a `heap_size` per AC3, no `requires: keyboard`.
   - `sources:` limited to `$SDK/input/libinput.c`, `$SDK/input/libinput_fd.c`, `$SDK/display/gfx.c`, `$SDK/ui/ui.c`, `$SDK/ui/ui_themes.c`, `$SDK/ui/ui_action_menu.c`, `$SDK/ui/ui_action_menu_draw.c`, `$SDK/ui/ui_text_entry.c`, `$SDK/ui/ui_vkbd.c`, `$SDK/ui/ui_vkbd_draw.c` and the app's own files (other `$SDK` files only if the Builder justifies them in the PR).
2. **Buffer.** One gap buffer of fixed capacity `EDIT_BUF_CAP`, allocated once at start. The file limit is `EDIT_FILE_MAX`. There is no per-line or per-keystroke allocation and no line table: positions are computed by scanning. Bytes are preserved verbatim. A file containing a NUL byte is refused as binary. Non-printable bytes and bytes ≥ 0x80 are drawn as `?`, and a tab is drawn as spaces to the next multiple of 4 columns. The line ending is detected from the first line (LF or CRLF), and a newline the user inserts uses that ending. Long lines soft-wrap on screen. The layout derives from `ui_size()` (ADR 024), never from hard-coded pixels.
3. **Launch.**
   - From any shell: `edit <path>`. A relative path resolves against the cwd from `duneos_bin_args()`.
   - A missing file opens an empty buffer marked new, created on save.
   - `edit` with no operand prints `usage: edit <file>` and exits 2.
   - An oversized, binary or directory operand is refused with a one-line reason and exit 1 (AC10).
4. **CardPuter controls (keyboard board).**
   - TEXT inserts `ch` at the cursor. VALIDATE inserts a newline. ERASE deletes the byte before the cursor, joining lines at a line start.
   - PREV/NEXT move one logical line, keeping the column clamped. ALT_PREV/ALT_NEXT move one byte across line boundaries.
   - BACK quits at once when the buffer is clean. When it is dirty, BACK opens a `ui_action_menu` with Save / Save and quit / Quit without saving / Cancel.
   - The cursor is always visible.
5. **T-Embed controls (no keyboard): line editing through the vkbd** (decided by default, Q1).
   - The wheel moves the current line. The double-click ALT latch is disabled (`alt_latch_off`).
   - VALIDATE opens "Edit line": the portable text entry, prefilled with the current line's text. Submit replaces the line, and Cancel leaves it unchanged.
   - MENU opens the action menu: Edit line / Insert line below / Delete line / Save / Save and quit / Quit without saving / Cancel.
   - BACK behaves as on the CardPuter.
   - A line longer than the text-entry capacity `EDIT_LINE_MAX` cannot be edited this way and says so. Hints use `duneos_input_intent_label()`.
6. **Prefill in libui.** Prefill is an additive SDK change to `ui_text_entry`/`ui_vkbd`, a setter or init variant that leaves existing callers' behaviour unchanged, host-tested in `tests/host/test_ui_vkbd.c`. It is documented in `docs/dev/sdk/ui-toolkit.md`. No ABI change, since the SDK is compiled into each app.
7. **Atomic save** (`edit_save`).
   - Write the whole buffer to `<path>.tmp`, check every `write` and the `close`, then replace `<path>`.
   - On `-EEXIST` from the rename (FAT), unlink `<path>` and rename again.
   - On any failure: remove the temp file, keep the original untouched where the failure precedes the replace, keep the buffer and its dirty flag, and show the reason (`strerror`).
   - Invariant: at every step of the sequence, a crash leaves either `<path>` with the old or the new complete content, or `<path>.tmp` with the new complete content. There is never a state where neither holds it.
8. **`files` integration.**
   - In the text viewer (`K_TEXT` only), VALIDATE opens the viewed file in `edit` on both boards. `files` passes the path in the `bin_args.h` format and hands off by `duneos_supervisor_chain()`. It gains FS_WRITE (permissions 869) to write the args file.
   - Relaunched by the watch after `edit` exits, `files` reopens in the edited file's directory with that file selected. BACK at its root then chains to the launcher (settings pattern), never into a restart loop.
   - When `files` itself runs as a shell's foreground child, it starts `edit` as its own foreground child (`duneos_child_spawn`) and waits, instead of chaining (Q6).
   - After `edit` has read a chained args file, no `/tmp/.exec_args` remains.
9. Register `edit` in `apps_sd` of `profiles/cardputer-full/profile.yaml` and `profiles/t-embed-full/profile.yaml` (required by `tools/dbt/tests/test_full_profiles_ship_every_bin.py`).
10. **Host tests and pytest.** `tests/host/test_edit_buf.c` and `tests/host/test_edit_save.c`, both added to `TESTS` in `tests/host/Makefile`. `tools/dbt/tests/test_edit_ram_ceiling.py`.
11. **Docs.**
    - A user page `docs/user/editing-text.md` in the `mkdocs.yml` user nav. It covers controls per board kind, the size limit and how saving works, with no ticket IDs (`test_wiki_is_product_docs.py`). Add a line in `docs/user/running-apps.md`.
    - ROADMAP: tick `ROADMAP.md:491` with a pointer to this spec, and add a §6 pending-board-runs row.
    - A `CHANGELOG.md` "Added" entry.

## Acceptance criteria

- [ ] AC1 — `apps/system/bin/edit/duneos.yaml` exists with `name: edit`, `permissions: 869`, `launchable: false` and `capabilities` containing `display`. Every `sources:` entry is a `$SDK/...` path or a file inside `apps/system/bin/edit/`. Verified by reading the file and by AC16's pytest.
- [ ] AC2 — `python3 tools/dbt.py buildall` builds `edit` (and `files`) with no error. That includes the symbol/permission import check (`tools/dbt/symcheck.py`) and the relocation check. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning. `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h` is empty (no ABI change).
- [ ] AC3 — The model header defines `EDIT_FILE_MAX` = 12288 and `EDIT_BUF_CAP` = 16384 (at least 4096 B of insert headroom) and `EDIT_LINE_MAX` = 128 (defaults, Q2). `test_edit_buf` asserts the following:
  - `sizeof` of the model struct is ≤ 64 B, because the text storage is the single caller-provided `EDIT_BUF_CAP` block.
  - Loading exactly `EDIT_FILE_MAX` bytes succeeds.
  - Loading `EDIT_FILE_MAX + 1` returns `-EFBIG` and leaves the model empty.
- [ ] AC4 — `test_edit_buf`: insert at the start, middle and end; ERASE at a line start joins the two lines; `ERASE` at offset 0 is a no-op. The text is checked byte for byte after a sequence of 1000 mixed inserts, deletes and moves against a reference string. When the buffer is full, insert returns `-ENOSPC` and the content and cursor are unchanged.
- [ ] AC5 — `test_edit_buf`, cursor rules:
  - PREV/NEXT keep the target column clamped to the target line's length.
  - ALT moves cross line ends.
  - After every operation of AC4's sequence, the view's top row keeps the cursor's visual row within the visible rows, for at least the two geometries 30x13 and 40x18 characters with soft-wrap.
- [ ] AC6 — `test_edit_buf`:
  - Bytes are preserved: a buffer loaded with CRLF, tabs, bytes 0x80..0xff and no final newline, then saved unedited, produces identical bytes.
  - A newline inserted into a CRLF file produces `\r\n`, and into an LF or empty file `\n`.
  - A file containing a NUL byte is refused with a distinct error code.
- [ ] AC7 — `test_edit_buf` covers the line operations used on the T-Embed: replace line, insert line below, delete line (including the last line and a one-line file). Each also leaves the buffer correct when the result would exceed `EDIT_BUF_CAP` (refused with `-ENOSPC`, unchanged).
- [ ] AC8 — `test_edit_save` drives the save routine through a fake filesystem with two behaviours: FAT-like (rename onto an existing path returns `-EEXIST`) and LittleFS-like (rename replaces). It asserts:
  - (a) A normal save leaves only `<path>` with the new bytes, on both behaviours, and no `<path>.tmp`.
  - (b) For a simulated crash after each filesystem call of the sequence, the invariant of Scope 7 holds.
  - (c) A failed `write`, short `write`, failed `close` or failed temp `open` returns the negative errno, leaves `<path>` with the old bytes and removes `<path>.tmp`.
  - (d) A missing parent directory returns `-ENOENT` and creates nothing.
- [ ] AC9 — `make -C tests/host test` passes with `test_edit_buf` and `test_edit_save` in the `TESTS` list. `python3 tools/dbt.py test` passes.
- [ ] AC10 — Refusals print one line to stdout and exit with a given code. Verified on the host by the pure argument/refusal helper in `test_edit_buf` and on the board by AC19:
  - `edit: <path>: too large (<n> bytes, limit 12288)` → exit 1
  - `edit: <path>: binary file` → exit 1
  - `edit: <path>: is a directory` → exit 1
  - no operand → `usage: edit <file>` → exit 2

  When a refusal happens after the display opened, it is also shown on screen until a key or for at most 5 s.
- [ ] AC11 — `tests/host/test_ui_vkbd.c` has a new case: the prefill entry point loads a string, ERASE removes its last character, and submit returns the edited string. A prefill longer than `cap - 1` is truncated, never overflowed. The existing cases pass unchanged.
- [ ] AC12 — `tools/dbt/tests/test_edit_ram_ceiling.py` reads only the git index (LEG-38) and asserts the following:
  - (a) `heap_size` ≥ `EDIT_BUF_CAP` + 4096, parsed from the header.
  - (b) `heap_size` ≤ 20480.
  - (c) The manifest has no `heap_size_psram` (v1: same limits on every board, Q3).
  - (d) The edit sources contain no `gfx_open(` buffered call, no `GFX_MODE_BUFFERED` and no `gfx_canvas_new`, so no screen-sized buffer exists on any board.
  - (e) `EDIT_BUF_CAP - EDIT_FILE_MAX` ≥ 4096.
- [ ] AC13 — On the built ELF, `python3 tools/dbt.py info` in `apps/system/bin/edit` reports `data + bss` ≤ 4096 B and an embedded `stack_size` ≤ 8192. Together with AC12(b), the arena footprint (data pool + heap pool + stack) is ≤ 32768 B. Checked by the Builder and recorded in the PR description.
- [ ] AC14 — `python3 tools/dbt.py system size` for the `cardputer-full` profile reports no new failure compared with origin/main.
- [ ] AC15 — `files`: `apps/user/files/duneos.yaml` has `permissions: 869`. Its source handles VALIDATE in the `K_TEXT` viewer by starting `edit` on that path, by chain when not a shell child and by spawn-and-wait when it is one. When relaunched by the ADR 031 watch, BACK at its root chains to the launcher. `python3 tools/dbt.py buildall` builds it.
- [ ] AC16 — `pytest tools/dbt/tests` passes. That includes `test_full_profiles_ship_every_bin.py` (edit is in both `-full` profiles), `test_bin_args_need_fs_read.py`, `test_gfx_apps_flush.py` and `test_wiki_is_product_docs.py`.
- [ ] AC17 — `docs/user/editing-text.md` exists, is listed under the user section of `mkdocs.yml`, and describes the controls on a keyboard board and on a wheel board, the 12 KB limit and the save behaviour. `docs/dev/sdk/ui-toolkit.md` documents the prefill entry point.
- [ ] AC18 — `ROADMAP.md:491` is ticked with a link to `specs/SPEC-edit-01.md`, §6 "Pending board runs" has an EDIT-01 row (boards M and T, AC19-AC25), and `CHANGELOG.md` `[Unreleased]` has an "Added" entry stating "No ABI change".
- [ ] AC19 — Headless, CardPuter over `usb_shell`, card prepared on a PC with `/sd/e12k.txt` (12288 B text), `/sd/e13k.txt` (12289 B text) and `/sd/ebin.bin` (contains a NUL):
  - `edit; echo $?` prints the usage line and `2`.
  - `edit /sd/e13k.txt; echo $?` prints the too-large line and `1`.
  - `edit /sd/ebin.bin; echo $?` prints the binary line and `1`.
  - `edit /sd; echo $?` prints the directory line and `1`.
- [ ] AC20 — Headless, CardPuter, `cardputer-full`: `free` is captured, then `run -b edit /sd/e12k.txt` is run. Then:
  - `ps` lists `edit`.
  - `free` is captured again and both outputs go into the ROADMAP row.
  - `klog` contains no `alloc failed` line for edit.
  - `kill edit` ends it.
  - `wc -c /sd/e12k.txt` still prints 12288, and `ls /sd` shows no `e12k.txt.tmp`.
- [ ] AC21 — Headless, T-Embed: same as AC19 and AC20 on `t-embed-full` over its shell (recovery `jtag_shell`/`usb_shell` per the board's setup).
- [ ] AC22 — Human, CardPuter:
  - Launcher → files → a `.txt` → VALIDATE opens it in edit.
  - Typing letters, Enter, Backspace (including joining two lines) and the four arrows behaves as Scope 4.
  - Esc on a dirty buffer opens the menu, and "Save and quit" returns to files in the file's directory with the file selected. The file viewer shows the new content.
  - BACK at files' root returns to the launcher.
- [ ] AC23 — Human, CardPuter: `edit /sd/new.txt` from the shell on a missing file, type a line, Save and quit: `cat /sd/new.txt` shows it. Then `edit` the file again, add a character and choose "Quit without saving": the file is unchanged. Also: a file filled near 16384 B by typing shows "buffer full" and refuses further text without corrupting the buffer. The tester may prepare a 12 KiB file and type past the 4 KiB headroom.
- [ ] AC24 — Human, T-Embed:
  - Launcher → files → `.txt` → knob press opens edit.
  - The wheel moves one line per detent.
  - A knob press opens the vkbd prefilled with the current line. Erasing and typing a character, then submitting, replaces the line.
  - A knob hold opens the action menu: Insert line below and Delete line work, and Save writes the file (checked in the files viewer).
  - The side key on a dirty buffer opens the quit menu.
  - The round trip returns to files, then to the launcher.
- [ ] AC25 — Human, both boards: after a save, power-cycling the board and reopening the file shows the saved content. A `.tmp` file left by a deliberate unplug during a save is the only case in which a `<path>.tmp` may remain, and it holds the complete new content.

## Out of scope

- Search, replace, undo, copy/paste, multiple buffers, syntax highlighting, UTF-8-aware cursor movement, inserting a tab character, and saving under another name.
- A file larger than `EDIT_FILE_MAX`: partial or windowed loading of big files.
- A per-board buffer size (`heap_size_psram`) in v1 (Q3).
- Kernel, loader, supervisor, ABI (`abi.h`, `symbols.c`), `fs_perm.c` and the shell's command resolution (`shell_cmds.c`).
- Any bspgen-generated file (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) and every `board.yaml`.
- ADR 026's `opens:` resolver. `files` hard-codes its single "edit this text file" action (Q7).
- Flash-image profiles other than the two `-full` ones. The `cardputer-release` sysbin margin is too small to absorb a new app.
- Fixing the user-doc claim that a bare command name is also searched in `/sd/apps` (`docs/user/running-apps.md`, contradicted by `shell_cmds.c:283-290`). It is recorded under Risks, not fixed here.

## Risks

- **RAM on the CardPuter.** About 30 KiB of arena for edit is in the range of tetris and splash, and only fits because ADR 031 removes the launcher and `files` first. In the shell-child path (Scope 8, Q6), `files` stays resident beside edit. When the shell is `usb_shell` with the launcher on screen, the launcher is resident too. That combination may fail to get its pool. A heap-pool failure must refuse the launch with a log line (MEM-01 `duneos_launch_heap_check`), never run degraded. AC20's `free` figures decide whether the constants of AC3 stand.
- **FAT rename semantics.** The unlink-then-rename fallback has a window where only `<path>.tmp` holds the content. That is acceptable under the invariant, but the user must know where the file is: the doc (AC17) says so. LittleFS `-EBUSY` applies when either path is open. The editor must close the source before the replace.
- **Display contention.** Started from `usb_shell` while the launcher or `g_shell` holds the panel, edit and the other app both draw. That is the same as every display app run from a shell today, and accepted.
- **Chain depth-1 (ADR 031).** If `files` does not take the chain back to the launcher, the user lands in a `files` restart loop. That is the bug settings already had to solve (`settings.c:682-704`).
- **FS_WRITE for `files`.** The bit widens `files`' authority from read-only browsing to mutation. Its code gains one writer (the args file), but the kernel no longer stops a future bug in it from writing anywhere.
- **T-Embed input.** The knob press is both "edit line" and, by default in libinput, half of a double-click. With `alt_latch_off` it is unambiguous, but the horizontal ALT pair is then unreachable, which is why lines soft-wrap. Encoder direction and detent feel need a human (AC24).
- **Stop/kill.** A stop request (ADR 060) or `kill` discards unsaved edits with no prompt and no autosave.
- **A NUL byte deep in a 12 KiB file** is detected only after reading it. The refusal must free nothing it did not allocate and leave nothing behind.
- **LEG-37 does not apply:** no kernel stack depth changes. LOADER-01/POSIX-02 do: every libc name edit uses must be exported or allowed by `tools/dbt/libc_pure.yaml`, or `dbt build` refuses the app (AC2).

## Open questions

All questions are decided by default, because the owner is unavailable. None is blocking.

- Q1 — What edits on the T-Embed: (a) view/scroll only; (b) line-level editing through the vkbd (edit line prefilled, insert line, delete line, save); (c) a free cursor with character insertion through the vkbd.
  Default: (b). (a) leaves a wheel board unable to fix a config line. (c) needs a character cursor that the single wheel cannot position without the ALT latch, and each keystroke costs several detents. (b) reuses `ui_text_entry`/`ui_vkbd` with one additive prefill entry point.
- Q2 — Size limits: `EDIT_FILE_MAX` 12288 / `EDIT_BUF_CAP` 16384 / `EDIT_LINE_MAX` 128, or a larger buffer (24 or 32 KiB).
  Default: 12288 / 16384 / 128. With a 4 KiB pool slack, the heap pool is 20480 B. That is the size tetris already gets on the CardPuter and fits the 48 KiB usable arena with the boot daemons. The constants live in one header, so AC20's measurement can move them in one edit with the tests following.
- Q3 — A larger buffer on PSRAM boards through `heap_size_psram`.
  Default: no in v1. It is one `.dap` for both boards, so the limit would have to become a runtime value, and the gain does not justify it before there is a user need.
- Q4 — Data structure: gap buffer or piece table.
  Default: gap buffer. One fixed allocation, so no fragmentation (ADR 008). Save is two linear writes, and the cost of moving the gap is bounded by 16 KiB. A piece table needs a piece array that grows with edits.
- Q5 — Where `edit` lives: `apps/system/bin/edit` (deployed to `/bin` or `/sd/bin`, reachable as `edit <file>`), or `apps/user/edit` (to `/sd/apps`, reachable only as `run edit <file>` unless the shell's lookup changes).
  Default: `apps/system/bin/edit`, with `launchable: false` so the launcher does not list it (edit always needs a file). The need asks for `edit <file>`, and the shell must not change.
- Q6 — How `files` starts edit: always chain (ADR 031); always spawn and wait; or chain when `files` is not a shell child and spawn-and-wait when it is.
  Default: the last option. Chaining from a shell child would end the shell's wait while edit still runs, so the prompt would come back under a full-screen app. Chaining otherwise keeps the CardPuter peak at `daemons + max(files, edit)`.
- Q7 — Should edit declare ADR 026 `opens: [".txt", ...]` and should `files` resolve through it.
  Default: no. ADR 026 is still "Proposed" and has no resolver. `files` offers edit for every file it already classifies as text, and `opens:` can be adopted when the resolver exists.
- Q8 — How the path reaches edit from `files`.
  Default: the existing exec-args file in the `bin_args.h` format, read by `duneos_bin_args()`, consumed and removed by edit when it was chained. No new mechanism and no ABI change. The price is FS_WRITE on `files` (Risks).
- Q9 — Behaviour on a CardPuter keyboard for commands that have no intent (Ctrl-S, Ctrl-X).
  Default: none. Codes below 0x20 never reach an app as an intent (`libinput.c` `keyboard_intent`), so Esc (BACK) is the single command key and opens the menu when the buffer is dirty. Reading raw keys would make edit one of the non-portable raw readers that ADR 042 enumerates.
- Q10 — Long lines: soft-wrap or horizontal scroll.
  Default: soft-wrap on both boards. With the T-Embed's ALT latch off there is no horizontal control, and one rule for both boards keeps one renderer.
- Q11 — Name and place of the temp file.
  Default: `<path>.tmp` beside the target, so the rename stays on one filesystem. It is the same convention as `libdune_prefs.c` and `iconcache.c`, and LFN is enabled.
- Q12 — Which profiles ship edit.
  Default: `apps_sd` of `cardputer-full` and `t-embed-full` only. The test requires it there. Flash stays minimal (ASSETS-01), and the release profiles are left to the owner.
