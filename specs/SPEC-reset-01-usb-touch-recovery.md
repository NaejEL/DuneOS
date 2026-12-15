Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/usb_touch.h, kernel/duneos_kernel/src/drivers/usb/usb_touch.c, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc_priv.h, kernel/duneos_kernel/CMakeLists.txt, tests/host/test_usb_touch.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/board_reset.py, tools/dbt/serial_ports.py, tools/dbt/kernel.py, tools/dbt/flashimg.py, tools/dbt/cli.py, tools/dbt/tests/test_board_reset.py, tools/dbt/tests/test_serial_ports.py, tools/dbt/tests/test_esp_usb_otg.py, apps/user/test_block/**, docs/user/flashing.md, docs/user/usb-file-transfer.md, docs/dev/build-and-flash.md, docs/dev/kernel-internals.md, docs/dev/dbt/overview.md, docs/dev/dbt/system-images.md, docs/dev/port-inventory.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-brick-01-no-unrecoverable-board.md, specs/SPEC-reset-01-usb-touch-recovery.md
Depends on: none
Priority: 1
Delivered when: the board run below (B1-B4) passes on both the M5Stack CardPuter and the LilyGo T-Embed CC1101 and is recorded in ROADMAP §6. This is a LEG-37 run: the change alters what both boards link and what the TinyUSB task runs, and a cycle never runs hardware. B1: from a normal boot, `dbt reboot --download` reaches the ROM port (303a:0009), then `dbt flash kernel` and `dbt system flash` reflash the board. B2: after `run test_block` (or the MEM-01 B9 sequence), `usb_shell` echoes nothing, and `dbt reboot --download` still reaches the ROM port with no physical action, then the reflash works. B3: in the same blocked state, `dbt reboot` (plain) brings DuneOS back and `usb_shell` answers. B4: no spurious reset: opening the CDC port in a terminal at 115200 and closing it 10 times, and running esptool's reset sequence against the DuneOS CDC port, reset nothing. No stack-overflow or end-of-stack watchpoint report on either board.
Verified: factory-run-20261215-181850

# SPEC — RESET-01: recover a hung TinyUSB board from the PC (1200-baud touch)

## Context

- **Owner request, 2026-12-15.** The CardPuter needed two physical power cycles in one afternoon. `usb_shell` was blocked: `stop launcher` then `run launcher` on the MEM-01 branch. TinyUSB and MTP still answered. Both TinyUSB boards have a battery, so unplugging USB resets nothing. The task watchdog watches only the idle tasks, so it never sees a blocked task (BRICK-01 lesson in `CLAUDE.md`, `specs/SPEC-brick-01-no-unrecoverable-board.md:19`).
- **The only software way into download mode today is the shell.**
  - `apps/system/bin/reboot/reboot.c:30-38` calls `duneos_reboot_download()`.
  - That function is at `kernel/duneos_kernel/src/drivers/usb/drv_usb.c:398-402`. It runs the pure `duneos_download_perform()` (`usb_boot_mode.c:3-7`): it sets `RTC_CNTL_FORCE_DOWNLOAD_BOOT` and then calls `esp_rom_software_reset_system`.
  - `docs/dev/dbt/system-images.md:110-112` and `SPEC-brick-01…md:24` both say "the only software path is `reboot download`".
- **The CDC callbacks are hooked through esp_tinyusb's config struct, not through `--wrap`.**
  - `drv_usb.c:310-325` fills `tinyusb_config_cdcacm_t`. In the non-console branch it sets `.callback_line_state_changed = drv_usb_cdc_line_state_cb` and `.callback_line_coding_changed = NULL` (`:323`).
  - `drv_usb_cdc.c:95-102` only records DTR.
  - The only `--wrap` in the kernel is for the MSC sector callbacks (`CMakeLists.txt:316-323`).
  - esp_tinyusb (`^2.0.1~1`, `kernel/duneos_kernel/idf_component.yml:10-13`) defines `tud_cdc_line_state_cb`/`tud_cdc_line_coding_cb` itself and calls these callbacks from the TinyUSB task. That task is not the shell task and no app task. With MTP it is also the task that runs MTP VFS calls (`drv_usb.c:292-296`).
- **Both boards are affected.** The CardPuter and the T-Embed are OTG with `console: none` (`boards/m5stack-cardputer/board.yaml:13`, `boards/lilygo-t-embed-cc1101/board.yaml:38`). They compile `usb_boot_mode.c` and `drv_usb_cdc.c` under `CONFIG_DUNEOS_DRV_USB_CDC` (`CMakeLists.txt:249-253`). In mode B (`usbmode jtag`, TinyUSB not installed), esptool already resets the board.
- **dbt today.**
  - `serial_ports.py` classifies `303a:4dae` as `duneos-cdc`, `303a:0009` as `rom-download` and `303a:1001` as `usb-serial-jtag` (`:10-29`).
  - It refuses a CDC target and tells the user to type `reboot download` (`:95-106`, `:154-169`, `:124-125`). dbt never sends that command itself.
  - `kernel.py:16-26`/`:84-92` (`flash kernel`) and `flashimg.py:817-850` (`system flash`) share `serial_ports.resolve()`. `wait_for_port()` (`:201-220`) waits for a known path only.
  - Commands are registered in `cli.py` (the `flash` parser is at `:622-638`, `cmd_system_flash` at `:400`).
- **Host tests.**
  - Pure C files are compiled from the shipped source with `-Werror` (`tests/host/Makefile:19` TESTS, `:533-541` rule for `test_usb_boot_mode`). Built binaries are listed in `tests/host/.gitignore`.
  - dbt tests fake the port records and enter through `dbt.cli.main` (`tools/dbt/tests/test_serial_ports.py:145-168`, `:233-256`). Some of them assert today's CDC refusal (`:191-197`, `:301-312`).
- **Gates the new files may trip.**
  - `tools/dbt/tests/test_magic_literals.py` / `tools/dbt/magic.py:104-122`: a kernel `#define` whose name has a lexicon segment (`BAUD`, `HZ`, `S`, `N`, `TX`, `RX`, `RST`, `EN`, …) and a literal value is flagged. MTP-02 had to rename macros for this reason (commit `1330628c`).
  - `dbt port-inventory --check` (`docs/dev/port-inventory.md:54-55` lists `drv_usb.c` and `drv_usb_cdc.c`).
- **Blocking repro.** `apps/user/test_hang` spins, so the task watchdog reboots the board. It is not a blocking repro. The shell's Ctrl-C only works in the line editor (`apps/system/shell_core/shell_core.c:228`), so a captured app that sleeps forever blocks `usb_shell` for good while the idle tasks and TinyUSB keep running.

## Scope

1. **Pure trigger state machine.** New files `usb_touch.h` and `usb_touch.c`, with no ESP-IDF, FreeRTOS, TinyUSB or register include. Inputs are "line coding set to rate R" and "line state DTR=d, RTS=r". The output is one action: none, download or reboot.
   - **Trigger (exact):** a DTR falling edge (DTR seen high, then low) while the last line-coding rate is exactly 1200 → download. The same with exactly 2400 → plain reboot (Q1).
   - **Never a trigger:**
     - any other rate;
     - a line-coding change alone;
     - DTR low with no earlier high;
     - a rate set after the drop;
     - RTS changes.
2. **Kernel wiring, in the TinyUSB callback context, for both TinyUSB boards.**
   - `drv_usb.c` sets `callback_line_coding_changed` in the non-console branch. `drv_usb_cdc.c`'s line-state callback feeds the state machine.
   - A download action calls the existing `duneos_reboot_download()`.
   - A reboot action resets the chip without running ESP-IDF shutdown handlers and without waiting on any lock or task (Q2).
   - `usb_touch.c` is compiled under `CONFIG_DUNEOS_DRV_USB_CDC`.
3. **New `dbt reboot [--download] [--port P]`, and an automatic pre-step in `dbt flash kernel` and `dbt system flash`.**
   - When the target resolves to an unambiguous running DuneOS CDC, dbt does three things in order:
     1. It sends `reboot download` (or `reboot`) to the shell at a rate that is not a trigger rate.
     2. If no ROM port appears within a short timeout (Q4), it does the 1200 touch (2400 for a plain reboot).
     3. It waits for the ROM port (or for the CDC to come back, for a plain reboot), then carries on exactly as today on a ROM port.
   - Multi-board ambiguity refusals stay as they are (Q10).
   - pyserial is imported lazily, behind an injectable seam.
4. **Blocking test fixture `apps/user/test_block`.** A captured app that blocks forever while yielding, so `usb_shell` is stuck and neither watchdog fires. It is never in a profile.
5. **Docs.**
   - User recovery steps.
   - Developer notes on the trigger contract and the dbt flow.
   - ROADMAP item and §6 board-run row.
   - CHANGELOG.
   - A BRICK-01 spec cross-reference.
   - Every "only software path is `reboot download`" claim is corrected.

## Acceptance criteria

- [ ] AC1 — `kernel/duneos_kernel/include/duneos/usb_touch.h` and `kernel/duneos_kernel/src/drivers/usb/usb_touch.c` exist. Neither has `#include` of `esp_`, `freertos/`, `tinyusb`, `tusb`, `soc/`, `hal/` or `driver/`. `tests/host/Makefile` has a `test_usb_touch` rule that compiles the **shipped** `usb_touch.c` with the suite's `-Werror` flags, and `test_usb_touch` is in `TESTS` and in `tests/host/.gitignore`.
- [ ] AC2 — `make -C tests/host test_usb_touch && tests/host/test_usb_touch` passes, and covers at least these cases:
  - (a) 1200 then DTR 1→0 gives download;
  - (b) 2400 then DTR 1→0 gives reboot;
  - (c) 115200, 9600, 1199 and 1201 then DTR 1→0 give none;
  - (d) 1200 with DTR staying 1 gives none;
  - (e) 1200 then DTR 0 with no earlier high (fresh state) gives none;
  - (f) 1200 then 115200 then DTR 1→0 gives none (the last rate counts);
  - (g) DTR 1→0 then 1200 gives none;
  - (h) esptool's 115200 DTR/RTS reset sequence gives none at every step;
  - (i) a second DTR 0 report after a fired drop gives none;
  - (j) RTS-only changes at 1200 give none.
- [ ] AC3 — In `drv_usb.c`, the non-console `tinyusb_config_cdcacm_t` (today `:320-323`) sets a non-NULL `callback_line_coding_changed`. `drv_usb_cdc_line_state_cb` and that callback both call the `usb_touch` state machine. A download action calls `duneos_reboot_download()`. No path from these callbacks takes `s_write_mutex`, calls `esp_restart`, or blocks. Verified by reading `drv_usb_cdc.c`/`drv_usb.c` and with `grep -n "usb_touch" kernel/duneos_kernel/src/drivers/usb/drv_usb*.c`.
- [ ] AC4 — `kernel/duneos_kernel/CMakeLists.txt` appends `src/drivers/usb/usb_touch.c` inside the existing `if(CONFIG_DUNEOS_DRV_USB_CDC)` block. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the board in `.duneos_board` (the cycle builds only the configured board; the other board's build is part of the board run).
- [ ] AC5 — `git diff main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty. No exported symbol or ABI struct changes, so `DUNEOS_ABI_VERSION` is not bumped.
- [ ] AC6 — The magic-literal gate (`tools/dbt/tests/test_magic_literals.py`) and the port-inventory gate (`tools/dbt/tests/test_port_inventory.py`) pass under `python3 tools/dbt.py test`, run after the work is committed (both gates read the index).
- [ ] AC7 — `dbt.cli.main(["reboot", "--help"])` exits 0, and its output names `--download` and `--port`. The parser is registered in `tools/dbt/cli.py`.
- [ ] AC8 — With an injected fake serial factory, the touch helper in `tools/dbt/board_reset.py`:
  - opens the device at exactly 1200 (download) or 2400 (plain);
  - asserts DTR, then deasserts it, then closes;
  - writes no byte.

  The shell-command helper opens the CDC at a rate that is not 1200 or 2400, and writes a line ending in `reboot download` (or `reboot`). Tested in `tools/dbt/tests/test_board_reset.py`.
- [ ] AC9 — `flash kernel`, sole CDC attached, shell answers. Entered via `dbt.cli.main(["flash","kernel","--flash-only"])` with faked port listings: a ROM record (`303a:0009`) appears after the shell command. Expected:
  - no touch is attempted;
  - exactly one esptool command runs, on the new ROM device, with `--before no-reset --after watchdog-reset`.
- [ ] AC10 — Same as AC9, but no ROM record appears before the shell timeout. Expected:
  - the touch at 1200 runs on the CDC device, after the shell command;
  - the ROM record that then appears is the one flashed.

  The ordering is asserted from the recorded calls.
- [ ] AC11 — Same as AC9, but no ROM record ever appears. Expected:
  - exit is non-zero (`SystemExit`) and no esptool command is built;
  - the message names both attempts, the shell command and the 1200 touch;
  - the message names the button fallback (G0 / knob).
- [ ] AC12 — AC9 to AC11 hold for `dbt.cli.main(["system","flash","--no-build","--profile","cardputer-recovery"])`, with the fixture style of `test_serial_ports.py:145-168`.
- [ ] AC13 — The existing ambiguity refusals still hold, with **no serial write and no touch**: CDC + JTAG with nothing configured, two CDC devices, and a CDC target while a ROM device is already attached. In `test_serial_ports.py`, every test that asserted a CDC refusal is either kept (ambiguous cases) or rewritten to assert the recovery flow (sole-CDC cases). None is deleted without a replacement.
- [ ] AC14 — `dbt reboot`:
  - (a) Plain, shell answers: the CDC record disappears and a CDC record returns within the bound, exit 0, no touch.
  - (b) Plain, shell silent: a touch at 2400, then the CDC returns, exit 0.
  - (c) `--download`: same flow as AC9 to AC11, ending in exit 0 with the ROM device printed.
  - (d) The target is `usb-serial-jtag`, `rom-download` or no Espressif device: non-zero exit, no serial write.
- [ ] AC15 — No new or changed dbt test needs pyserial, hardware, the network or `tools/dbt.py`. They enter via `dbt.cli.main` or module functions and inject `list_records`, the sleep and the clock. No test reads a gitignored path (`_PORT_FILE` is redirected into `tmp_path`). `python3 tools/dbt.py test` passes.
- [ ] AC16 — `apps/user/test_block/duneos.yaml` and `test_block.c` exist, and the app blocks forever while yielding. The manifest has neither `heap_size` nor `wdt_timeout_ms`. `cd apps/user/test_block && python3 ../../../tools/dbt.py build` passes, including symcheck. A test in `test_board_reset.py` asserts the manifest constraint, and that `test_block` is in no `profiles/*/profile.yaml` `apps_flash`/`apps_sd`.
- [ ] AC17 — User docs.
  - `docs/user/flashing.md` has a recovery subsection in "If the board seems frozen". It gives:
    - `dbt reboot --download` and `dbt reboot`;
    - the exact trigger (1200 or 2400, then a DTR drop);
    - the fact that a plain terminal at another rate never triggers it;
    - the fact that USB-Serial-JTAG boards do not need it.
  - The "Flashing a native-USB board" and Troubleshooting sections no longer tell the user to type `reboot download` first before `dbt flash`.
  - `docs/user/usb-file-transfer.md:39` mentions `dbt reboot --download`.
- [ ] AC18 — Developer docs.
  - `docs/dev/build-and-flash.md`: the `303a:4dae` row (`:116`) describes the shell command → 1200 touch → ROM wait, with the timeouts. A short trigger-contract paragraph names `usb_touch.c` and the host test.
  - `docs/dev/kernel-internals.md`: the BRICK-01 watchdog section (`:191-`) states that a blocked shell is recovered by the touch, from the TinyUSB task.
  - `docs/dev/dbt/overview.md`: the verb table lists `reboot`.
  - `docs/dev/dbt/system-images.md:110-112` no longer says `reboot download` is the only software path.
  - `mkdocs.yml` is unchanged, because no page is added (Q6).
- [ ] AC19 — ROADMAP, CHANGELOG and claim cleanup.
  - `ROADMAP.md` has a `[~] RESET-01` item beside BRICK-01 (around `:2089`) and a §6 "Pending board runs" row with B1 to B4 for M + T.
  - `CHANGELOG.md` `[Unreleased]` → `### Added` has a RESET-01 entry that says "ABI unchanged".
  - `specs/SPEC-brick-01-no-unrecoverable-board.md` has a line pointing to `specs/SPEC-reset-01-usb-touch-recovery.md`, next to the claim at `:24`.
  - `grep -rn "only software" docs specs/SPEC-brick-01-no-unrecoverable-board.md` finds no remaining claim that `reboot download` is the only software path.

Board run (MANUAL, post-merge, not verifiable by the cycle): B1 to B4 as written under "Delivered when", on the CardPuter (M) and the T-Embed (T).

## Out of scope

- bspgen-generated files and every `boards/*/board.yaml`. No board needs a new key.
- `abi.h`, `symbols.c`, and the `reboot`/`usbmode` apps (their behaviour is unchanged).
- MTP/MSC code (`mtp*.c`, `drv_usb_msc_io.c`, `msc_guard.c`).
- The console-mode branch (`CONFIG_ESP_CONSOLE_USB_CDC`), which no board uses (Q8).
- `system.recovery_path_error()`: the rule is kept (Q11).
- The web flasher text (`tools/dbt/release_pages.py`).
- The TUI.
- `dbt shell run` (ROADMAP 25.7).
- USB-Serial-JTAG and UART boards.
- `CLAUDE.md`.
- A new ADR (Q7).
- `.github/workflows/ci.yml`: the host suite already runs every `TESTS` entry.

## Risks

- **The touch depends on the TinyUSB task being alive.** With MTP, that task also runs VFS/SD calls (`drv_usb.c:292-296`). An SD operation that blocks there stops the touch too. The BRICK-01 liveness sections should reboot the board in that case, but this spec does not close that gap. Docs must say the touch covers a stuck **app or shell task**, not a stuck USB task.
- **Accidental triggers.**
  - Linux keeps termios per tty. A tool left at 1200 that later closes the port would fire. Re-enumeration after any reset recreates the tty at 9600, which limits the exposure.
  - ModemManager-style probers are unlikely to use 1200.
  - B4 checks a plain terminal and esptool's reset.
- **A reset during an MTP write is a power loss for FAT.** This is the same exposure as `reboot download` today, and it is the user's deliberate act.
- **Reboot path.** `esp_restart` from the USB task could block in a shutdown handler on a lock that a stuck task holds. Hence Q2.
- **A queued command fires later.** The `reboot download` line sent to a blocked shell stays in the CDC RX buffer. If the touch fails and the app later returns, the shell runs it late.
- **LEG-37.** Both boards' link and TinyUSB task stack change. The cost is tiny (a few bytes of static state, one call frame), but this is unmeasured until B1 to B4.
- **The magic-literal gate.** Macro names for 1200 and 2400 must avoid lexicon segments (`BAUD`, `S`, `N`, …). Use `RATE` for example.
- **Port-inventory.** If `drv_usb_cdc.c` gains a new touchpoint category, its row at `docs/dev/port-inventory.md:55` must follow.
- **Existing tests.** The `test_serial_ports.py` tests that assert the CDC refusal change meaning. Rewriting them must not weaken the ambiguity guarantees (AC13).

## Open questions

- Q1 — Plain-reboot rate: 2400, another rate, or no plain-reboot trigger?
  Default: 2400. On CDC-ACM the rate is only a SET_LINE_CODING value, so any value works. 2400 is a standard termios constant (`B2400`), which pyserial sets on Linux, macOS and Windows with no custom-baud path. No terminal, esptool (115200, then ≥ 9600 flash rates) or the Arduino convention (1200 only) uses it.
  Answer: 2400. On CDC-ACM the rate is only a SET_LINE_CODING value, so any value works. 2400 is a standard termios constant (`B2400`), which pyserial sets on Linux, macOS and Windows with no custom-baud path. No terminal, esptool (115200, then ≥ 9600 flash rates) or the Arduino convention (1200 only) uses it. (default applied automatically)
- Q2 — Reset primitive for the plain reboot: the ROM software reset, or `esp_restart()` (which runs shutdown handlers)?
  Default: the ROM software reset, the same primitive as `duneos_reboot_download()`. It cannot block on a lock held by a stuck task.
  Answer: the ROM software reset, the same primitive as `duneos_reboot_download()`. It cannot block on a lock held by a stuck task. (default applied automatically)
- Q3 — Should the trigger also require 8N1 (data bits, parity, stop bits)?
  Default: no. Rate plus DTR falling edge only, as in the Arduino-ESP32 and TinyUSB examples. pyserial defaults to 8N1 anyway.
  Answer: no. Rate plus DTR falling edge only, as in the Arduino-ESP32 and TinyUSB examples. pyserial defaults to 8N1 anyway. (default applied automatically)
- Q4 — Timeouts: how long to wait for the shell to answer, and for the ROM port after the touch?
  Default: 3 s for the shell (loading `/bin/reboot.dap` takes well under 1 s), then 10 s for the ROM or CDC to enumerate. Both are named constants in `board_reset.py`, with a 100 ms poll as in `serial_ports.REENUM_POLL_S`.
  Answer: 3 s for the shell (loading `/bin/reboot.dap` takes well under 1 s), then 10 s for the ROM or CDC to enumerate. Both are named constants in `board_reset.py`, with a 100 ms poll as in `serial_ports.REENUM_POLL_S`. (default applied automatically)
- Q5 — Opt-outs: a `--no-touch` dbt flag, or a Kconfig option to compile the trigger out?
  Default: neither. Fewer knobs, and the trigger is inert unless the exact sequence is sent.
  Answer: neither. Fewer knobs, and the trigger is inert unless the exact sequence is sent. (default applied automatically)
- Q6 — Developer docs placement: a new `docs/dev/usb-recovery.md` page, or the existing pages?
  Default: the existing pages (`build-and-flash.md`, `kernel-internals.md`, `dbt/overview.md`, `dbt/system-images.md`). So `mkdocs.yml` stays unchanged.
  Answer: the existing pages (`build-and-flash.md`, `kernel-internals.md`, `dbt/overview.md`, `dbt/system-images.md`). So `mkdocs.yml` stays unchanged. (default applied automatically)
- Q7 — BRICK-01 has no ADR (ADR 052 only cites it). Write a new ADR for the touch?
  Default: no new ADR. The cross-reference goes in the BRICK-01 spec and ROADMAP, and the ADR count stays 57.
  Answer: no new ADR. The cross-reference goes in the BRICK-01 spec and ROADMAP, and the ADR count stays 57. (default applied automatically)
- Q8 — Should the touch also be wired in the `CONFIG_ESP_CONSOLE_USB_CDC` branch (`drv_usb.c:312-318`)?
  Default: no. No board uses it, and the console subsystem owns the callbacks there.
  Answer: no. No board uses it, and the console subsystem owns the callbacks there. (default applied automatically)
- Q9 — What does `dbt reboot` do on a USB-Serial-JTAG or ROM port?
  Default: it refuses with a non-zero exit and a message saying esptool resets that board. dbt calls no esptool for it.
  Answer: it refuses with a non-zero exit and a message saying esptool resets that board. dbt calls no esptool for it. (default applied automatically)
- Q10 — With several boards attached, when does the automatic recovery run?
  Default: only when the target CDC is unambiguous (named by `--port`, configured and listed, or the sole Espressif device) **and** no ROM device is already attached. Every other case keeps today's refusal.
  Answer: only when the target CDC is unambiguous (named by `--port`, configured and listed, or the sole Espressif device) **and** no ROM device is already attached. Every other case keeps today's refusal. (default applied automatically)
- Q11 — Now that the touch exists, should `system.recovery_path_error()` stop requiring `usb_shell` and `reboot` in TinyUSB profiles?
  Default: no. The shell is still the primary path, and the touch depends on the TinyUSB task being alive.
  Answer: no. The shell is still the primary path, and the touch depends on the TinyUSB task being alive. (default applied automatically)
- Q12 — Blocking fixture: a new `test_block` app, or a mode argument on `test_hang`?
  Default: a new `apps/user/test_block`. `test_hang`'s spin behaviour is pinned by `test_watchdog_policy.py:155-162` and by docs (`kernel-internals.md:213`).
  Answer: a new `apps/user/test_block`. `test_hang`'s spin behaviour is pinned by `test_watchdog_policy.py:155-162` and by docs (`kernel-internals.md:213`). (default applied automatically)
