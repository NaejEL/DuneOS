# SPEC — SERIAL-RX-01: files to the SD card over the serial shell

Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/rx/**, apps/system/bin/rb/**, apps/system/bin/stty/**, apps/system/bin/sha256sum/**, apps/system/bin/companion/duneos.yaml, apps/system/bin/companion/sha256.c, apps/system/bin/companion/sha256.h, lib/xymodem/**, lib/sha256/**, apps/system/shell_core/shell_core.c, apps/system/shell_core/shell_cmds.c, apps/system/shell_core/shell_wait.h, apps/system/uart_shell/uart_shell.c, apps/system/usb_shell/usb_shell.c, apps/system/jtag_shell/jtag_shell.c, arch/xtensa_esp32s3/hal/hal_uart.c, profiles/groups/cli-core.yaml, profiles/m5stack-core-default/profile.yaml, profiles/m5stack-core-led/profile.yaml, profiles/m5stack-core-netram/profile.yaml, tools/dbt/sdtarget.py, tools/dbt/serialtarget.py, tools/dbt/xymodem.py, tools/dbt/shell.py, tools/dbt/serial_ports.py, tools/dbt/cli.py, tools/dbt/system.py, tools/dbt/tests/**, tests/host/**, tests/board/**, docs/user/deploying.md, docs/user/commands.md, docs/dev/dbt/overview.md, docs/adr/052-usb-file-transfer-is-mtp-not-msc.md, project/roadmap/board-runs-pending.md, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml, specs/SPEC-serial-rx-01.md, .knowledge/**, project/**, docs/dev/**
Delivered when: the verifier approves, CI is green, and the board runs AC9 to AC12 pass (M5 Core with an SD card in its slot, then the CardPuter).

## Context
The M5Stack Core (plain ESP32 behind a CP2104) has no USB device controller, so its card can never appear on the PC. The owner accepts the BusyBox way (2026-12-23): receive files over the serial shell, and let `dbt deploy` / `dbt system deploy` do it alone when the board has no MTP. Boards with MTP keep it.

What the code says today:
- **The shell eats the bytes.** While a command runs, `sh_poll_ctrl_c()` reads the console 16 bytes at a time to look for Ctrl-C. A receiver would lose data to it.
- **A command's fd 0 is not 8-bit clean.** It is ESP-IDF's console, which turns CR into LF. `/dev/uart0` itself is raw: `drv_uart.c` and `hal_uart.c` translate nothing.
- **The rate can already change.** `TCSETS` on `/dev/uart0` works, up to the ESP32's 5 Mbaud.
- **The receive buffer is 256 B plus a 128 B FIFO:** 33 ms of data at 115200, 8 ms at 460800, 4 ms at 921600.
- **Only klog errors reach the UART.** Other klog levels stay in the ring; ESP-IDF's own log lines also reach it.
- **dbt can pick the wrong board.** `resolve_target` takes any DuneOS MTP device. With the M5 selected and a CardPuter plugged in, it would write the M5's tree on the CardPuter.

### Figures
The SD tree of `m5stack-core-default` is **540 files, 6 285 536 B**: 528 icon images (2 961 024 B), 11 `icons.pack` (3 170 904 B) holding the same images, one wallpaper (153 608 B). It has no program (`apps_sd` is empty, they are in flash) and no splash logo (the board has no `etc/` art). The launcher reads the pack first; a single image is only its fallback. Without the 528 duplicates: **12 files, 3 324 512 B**. All 106 programs of the tree would add 1 834 216 B.

Computed, at 1029 B per 1 KiB block, 5 ms per block for the SD write and the ACK, 0.1 s per file:

| Rate | 540 files | 12 files |
| --- | --- | --- |
| 115200 | 11 min | 5 min 10 s |
| **460800** | 3 min 50 s | **1 min 30 s** |
| 921600 | 2 min 40 s | 55 s |

| Way to send a tree | Overhead for 540 files | Verdict |
| --- | --- | --- |
| One `rx` session per file | about 1.5 s each (prompt, start, status): 13 min | no |
| tar stream and `tar -x` | +0.41 MB (36 s at 115200); a failure restarts everything; the archive is written to the card first | no |
| **YMODEM batch (`rb`)** | about 0.1 s each: 54 s; carries name and exact length; retried per file | **yes** |

One changed 20 KB program costs about 12 s at 460800, most of it the board's reset when the port opens.

## Scope
1. **`rx FILE`** (BusyBox). XMODEM: asks for CRC with `C`, falls back to the 8-bit checksum, accepts 128 and 1024-byte blocks, acknowledges a repeated block, gives up after 10 errors in a row with CAN. As in BusyBox, three or more trailing 0x1A are removed from the last block: XMODEM carries no length, so a file can keep one or two padding bytes, or lose real trailing 0x1A bytes. The README says so and points to `rb`. Deviations: exit status 0 on success and 1 on failure (BusyBox's source returns the reverse), and scope item 3.
2. **`rb [-y]`** (lrzsz). YMODEM batch into the current directory: creates missing folders, writes the exact length from the header. An existing file is refused without `-y`. An absolute name or one with `..` is always refused.
3. **No half-written file.** Both write a temporary name in the same folder and take the final name only after the last block, the right size (`rb`) and a successful `close`. Any failure or stop removes the temporary file. Each block is on the card before its ACK, so an SD write never meets incoming data.
4. **`stty [-F DEV] [SPEED | raw | sane | -a]`** and **`sha256sum FILE...`**, with Linux output. Any other option is refused by name.
5. **The console during a transfer, as on Linux.** A serial shell sets `ISIG` on its console and watches for Ctrl-C only while it is set. `rx` and `rb` put the line in raw mode, wait until the shell's last read has ended, then send the first `C`. They restore the line on exit; the shell restores it when a command was killed. The shell exports `TTY` (its device), which `rx` and `rb` open. Without it (telnet) they refuse with a message.
6. **dbt: a third target**, same interface as the other two, using the session and port lock of `dbt shell`.
   - Chosen for a board that declares neither `usb.mtp` nor `usb.msc` and has `console: uart`, after an explicit path, a mounted card and `.duneos_sd`. Such a board is never sent to an MTP device. `--serial [PORT]` and `--baud N` force it.
   - The port is `--port`, the configured one, or the only USB-UART bridge attached. dbt reads `/board.info` and refuses another board, and refuses when no card is mounted.
   - One `rb` session per run, at 460800, typed so that the line returns to 115200 when `rb` ends for any reason. If nothing answers at 460800, it retries at 115200.
   - Every file sent is compared by `sha256sum`: a mismatch is removed, sent once more, then reported failed. Before sending a file the manifest does not vouch for, dbt asks for the checksum already on the card, so an interrupted deployment resumes.
   - The manifest, removal of what is no longer shipped, `--force` and the summary behave as today; progress shows bytes and time left.
   - `icons.pack` files are sent, their single-image duplicates are not (Q1).
7. **Personal files.** dbt names only paths it is about to write or its manifest records. It never lists a folder of the card.
8. **Pages.** `apps/system/bin/rx/README.md` (also covers `rb`), and one README each for `stty` and `sha256sum`. `deploying.md` gets the serial case, `commands.md` one line per command.

## Acceptance criteria
- [ ] AC1 — `tests/host/test_xymodem.c` compiles the shipped receiver against a simulated line and checks the exact bytes received: 128 and 1024 blocks, CRC and checksum, flipped, lost and inserted bytes, repeated block, lost ACK, block number wrap past 255, false EOT, empty file, sizes 1, 127, 128, 129, 1023, 1024, 1025, name over 128 B, refused names.
- [ ] AC2 — Same suite: for a CAN from the sender, 10 errors, a full card, a failing `close` and silence, the final name is absent or still holds the old file, no temporary file is left, the status is 1. Silence in mid-transfer ends within 15 s and at the start within 100 s, by the simulated clock.
- [ ] AC3 — A pytest runs dbt's sender against the host build of `rb` on a pseudo-terminal at error rates 0, 1e-5 and 1e-4 per byte, and with log lines injected towards the PC: every file is identical or reported failed, never silently different.
- [ ] AC4 — A pytest runs lrzsz against the same build: `sx`, `sx -k`, `sb -k` and `sb -k -f` on a tree. It skips with a reason when lrzsz is absent; CI installs lrzsz, so it runs there.
- [ ] AC5 — A host test of the shell: bytes sent to a running raw-mode command are neither read nor replayed by the shell; with `ISIG` set, Ctrl-C still stops the command with status 130; after a killed command the line settings are the previous ones.
- [ ] AC6 — Pytests of the target on a fake board: automatic choice per board, M5 selected with an MTP CardPuter attached (never written), wrong `/board.info`, two bridges (refused), no card, second session refused by the lock, unchanged tree sends 0 files, removal limited to recorded files, resume after a lost port, fallback to 115200. A card holding unrecorded files sees no command that names them or lists their folder.
- [ ] AC7 — RAM: no kernel static growth (`dbt ram-ledger static --check` passes for m5stack-core and m5stack-cardputer), at most 64 B more in `uart_shell`. `dbt info` for the M5: `rx` and `rb` at most 6144 B of code and 2048 B of data each, `stack_size` at most 4096.
- [ ] AC8 — `python3 tools/dbt.py test`, `buildall`, `flash kernel --build-only` for m5stack-core and m5stack-cardputer, and `system check` and `system size` for their profiles pass; CardPuter images hold none of the four new commands; `DUNEOS_ABI_VERSION` is unchanged; the CI floor follows the collected count.
- [ ] AC9 — **M5 Core, headless, launcher running:** `dbt system deploy` to a card without the tree ends with 0 failed, every checksum equal, and prints duration and blocks resent. Target: at most 3 min and at most 1 % resent at 460800. Above 1 %, the UART interrupt threshold in `hal_uart.c` is lowered and the run repeated, with three boots of each bench board (LEG-37). `free` shows `rb`'s use during the run and returns to within 512 B of its start.
- [ ] AC10 — **M5 Core:** a second deploy sends 0 files; one changed file sends 1. A file put on the card beforehand and unknown to dbt keeps its checksum.
- [ ] AC11 — **M5 Core, owner present once:** the USB cable is pulled mid-file. Afterwards that final name is absent or unchanged, no temporary file remains, the shell answers at 115200, and a new deploy sends only the rest. The owner then sees the launcher's icons in two themes and the wallpaper.
- [ ] AC12 — **CardPuter:** `tests/board/smoke.yaml` passes, Ctrl-C on `sleep 30` gives 130, `dbt system deploy` still announces an MTP target, klog holds no alert.

## Out of scope
- MTP on the Guition (its own spec), and any change to MTP or MSC.
- Sending a file from the board (`sx`): it needs a second protocol half on each side and one more program, so it is not nearly free. dbt reads the manifest with `cat`. `dbt screenshot` stays unavailable over serial and says so.
- ZMODEM, YMODEM-g, hardware flow control, a `/dev/tty` node, any ABI change, bspgen-generated files.

## Risks
- **The M5 has little RAM.** With the launcher running, a past bench run measured a largest free code extent of 15 984 B; the AC7 bounds keep `rx` and `rb` well inside.
- **Receive overrun at 460800.** The default UART interrupt leaves 8 bytes of margin (174 µs). A lost byte costs one resent block, never wrong data. AC9 measures it.
- **Log lines during a transfer** can look like a reply and cause a resend. Block numbers, lengths and checksums keep the result right.
- **The shell change touches every serial board.** A mistake breaks Ctrl-C; AC5 and AC12 cover it.
- **Replacing a file the launcher has open.** FatFs file locking is off, so the launcher may draw stale data until it restarts. MTP has the same limit today.
- **A replaced file** is deleted just before the rename: a power cut in between leaves it missing until the next deploy, never half-written.
- **Opening the port resets the M5**, so every deployment starts with a boot.

## Open questions
- Q1 — Send the 528 single icon images over serial? (a) no, the packs hold every icon of every theme; (b) yes, for an identical card.
  Default: (a). It saves 2 min 20 s at 460800. The device still renders any icon a pack lacks.
- Q2 — Three commands more than the `rx` asked for? (a) `rb`, `stty`, `sha256sum`; (b) `rx` alone.
  Default: (a). XMODEM has neither names nor lengths, and (b) costs 13 minutes of overhead for a full tree.
- Q3 — Transfer rate: 460800 or 921600?
  Default: 460800. dbt already flashes this board through the same CP2104 at that rate, and 921600 halves the buffer margin to save about 35 s.
- Q4 — How does `rx` find its console? (a) a `TTY` variable set by the shell, as zsh does; (b) a `/dev/tty` node in the kernel.
  Default: (a). It needs no kernel change; (b) is closer to Linux but needs a controlling-terminal notion the kernel lacks.
- Q5 — Which images get the four commands? (a) the M5 profiles only, listed as excluded from `cli-core` with the reason; (b) every board.
  Default: (a). The other bench boards have or will get MTP, and the CardPuter release image is close to its flash margin.

## Orchestrator notes

- Owner decision of 2026-12-23: the M5Stack Core, which has no USB device controller, receives files over its serial shell. Every question keeps its default.
- Base: `factory/shell-run-01` (the `run` command is gone, `NAME &` starts a job). Read `run X` in this spec as `X` and `run -b X` as `X &`; line numbers moved. The next train renames the services to their Linux names: name no service in new code or scripts.
- The CardPuter's launcher and shell have no spare exec memory: `usb_shell` may not grow by more than the spec allows, and a growth is reported with its bytes.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.

## If this cycle starts again

It may be cut by a time limit; its work is then in the tree. When `.harness/runs/` already holds `builder-*.md` or `verifier-*.md` at the start, read them first and close every finding still open instead of starting over.
