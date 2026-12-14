Status: DELIVERED
Blocking questions: none
Files scope: boards/lilygo-t-embed-cc1101/**, profiles/t-embed-*/**, tools/dbt/release_pages.py, tools/dbt/tests/**, tools/duneos-bspgen.py, tools/dbt/flashimg.py, tools/dbt/capabilities.py, docs/dev/**, docs/user/**, docs/nfc-usb-relay.md, docs/javascripts/**, README.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: none
Priority: 1

# SPEC — USB-03: the T-Embed shows its SD card as a USB drive

## Context

Plugged into a PC, the CardPuter appears as a USB drive holding `/sd`, plus a CDC serial port running `usb_shell`. Its `board.yaml` declares `usb: { mode: otg, msc: { backend: sd }, cdc: { enabled: true } }` and `console: none`.

The T-Embed CC1101 (`boards/lilygo-t-embed-cc1101/board.yaml`) declares no `usb:` section and `console: usb_jtag`. The PC sees only the chip's USB-Serial-JTAG port (`303a:1001`), and the SD card cannot be reached from the PC. The owner expects the same behaviour as the CardPuter on every board that has an SD card.

GPIO19/20 (USB D-/D+) are unused on the T-Embed. The whole stack is already board-declarative:
- bspgen emits the TinyUSB, MSC and CDC configuration from `usb:`;
- `flashimg.py` `safe_init_app()` picks `usb_shell` when `usb.cdc.enabled` is set;
- `usbmode jtag|otg` switches the next boot.

So the change should be mostly declarative. The builder confirms this by reading bspgen and `capabilities.py`, not by assuming it.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- **`boards/lilygo-t-embed-cc1101/board.yaml`:**
  - Set `console: none` and add `usb: { mode: otg, vid: 0x303A, pid: 0x4DAE, msc: { backend: sd }, cdc: { enabled: true } }`, the same values as the CardPuter.
  - Update the comments that cite `console: usb_jtag` and `jtag_shell`, including the recovery-pin comment. `/init.yaml.safe` now starts `usb_shell`.
- **`boards/lilygo-t-embed-cc1101/init.yaml`:** it already starts `/bin/usb_shell.dap`. Keep it, and check that nothing else in that file assumes JTAG.
- **bspgen and generators:** if any code path special-cases the T-Embed, or a PSRAM board, in a way that blocks `mode: otg`, fix it in the generator, never in generated files. If nothing needs to change, do not touch them.
- **Web flasher note (`tools/dbt/release_pages.py`, T-Embed entry):** in OTG mode the browser can no longer reset the board on its own. Give it the same download-mode instruction as the CardPuter, adapted to the T-Embed: hold the knob button (GPIO0, BOOT) while plugging in or pressing reset, then release; or type `reboot download` in the DuneOS shell.
- **Docs:** the T-Embed board page and any user page that describes the T-Embed USB port, console or flashing, under `docs/user/**` and `docs/dev/**` (grep `usb_jtag`, `jtag_shell`, `t-embed`, `T-Embed`). Also `CLAUDE.md` where it states the T-Embed uses `jtag_shell`.
- **ROADMAP:** add a line under the board-run follow-ups or §6 pending board runs: "USB-03 — T-Embed USB drive + CDC shell, needs a human check". Add a CHANGELOG `[Unreleased]` entry.
- **Tests (pytest, regenerate into `tmp_path`, never read gitignored files):**
  - the T-Embed `board.yaml` produces the TinyUSB/MSC/CDC config fragment and `CONFIG_ESP_CONSOLE_NONE=y`;
  - `safe_init_app()` returns `usb_shell` for the T-Embed;
  - the T-Embed flash-page note mentions the knob/BOOT button.
  - Adjust any existing test that pinned the T-Embed to `jtag_shell` or `usb_jtag`.

## Acceptance criteria

1. Regenerating the T-Embed board from `board.yaml` yields the same `usb`/MSC/CDC Kconfig as the CardPuter, plus `CONFIG_ESP_CONSOLE_NONE=y`.
2. `safe_init_app("lilygo-t-embed-cc1101")` returns `usb_shell`.
3. `python3 tools/dbt.py flash kernel --build-only` builds for the T-Embed, and `buildall` stays green.
4. The flash-page data for the T-Embed carries a download-mode instruction (knob/BOOT button or `reboot download`), not "No button sequence needed".
5. No tracked doc still says the T-Embed console is USB-Serial-JTAG or that its safe shell is `jtag_shell`.
6. `python3 tools/dbt.py test` and `make -C tests/host test` pass.

Delivered when: merged on main; hardware check (USB drive visible, CDC shell, recovery pin) listed in ROADMAP §6.
