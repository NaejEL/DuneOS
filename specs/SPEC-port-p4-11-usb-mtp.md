# SPEC — PORT-P4-11: the Guition's SD card over USB (MTP) and its shell, on the one connector used today

Status: APPROVED
Blocking questions: none
Files scope: boards/guition-jc4880p443c/board.yaml, boards/guition-jc4880p443c/init.yaml, boards/guition-jc4880p443c/ram_budget.yaml, profiles/guition-jc4880p443c-default/profile.yaml, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/board_reset.py, tools/dbt/serial_ports.py, tools/dbt/capabilities.py, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/sdkconfig_check.py, tools/dbt/tests/**, kernel/duneos_kernel/src/drivers/usb/**, kernel/duneos_kernel/include/duneos/usb_boot_mode.h, kernel/duneos_kernel/include/duneos/usb_touch.h, kernel/duneos_kernel/include/duneos/hal_usb.h, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/sources.cmake, kernel/duneos_boot/duneos_boot.c, arch/riscv32/**, platform/esp_idf/duneos_entry/platform.c, platform/esp_idf/setup.cmake, kconfig/sdkconfig.usb-fallback, apps/system/jtag_shell/**, apps/system/usb_shell/**, apps/system/bin/reboot/**, apps/system/bin/usbmode/**, tests/host/**, tests/board/guition-usb.yaml, .github/workflows/ci.yml, docs/user/usb-file-transfer.md, docs/user/flashing.md, docs/user/what-is-duneos.md, docs/dev/usb-mtp.md, docs/dev/adding-a-board.md, docs/adr/052-usb-file-transfer-is-mtp-not-msc.md, docs/adr/072-riscv32-arch-layer.md, project/port-inventory.md, project/roadmap/platform.md, project/roadmap/board-runs-pending.md, README.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-port-p4-11-usb-mtp.md, .knowledge/**, tests/board/**, project/**, docs/dev/**
Delivered when: the gates pass, stages B0 to B4 of AC14 and the functional run AC15 pass on the Guition, and the regression run AC16 passes on the CardPuter and the T-Embed. No physical action by the owner is expected.
Verified: factory-run-20261224-084219

## Context

**Need (owner, 2026-12-23).** The Guition JC4880P443C (ESP32-P4) must behave like the ESP32-S3 boards on the USB connector already in use: one cable for the shell, the files and flashing. "DuneOS Storage" shows up over MTP (ADR 052), the board keeps using its card, and `dbt deploy` and `dbt system deploy` find it by themselves. The second, "High speed" connector was rejected as not ergonomic.

**The connector is on PHY 0.**
- The P4 has two full-speed PHYs: PHY 0 on GPIO24/25 and PHY 1 on GPIO26/27 (ESP-IDF 6.0.1 `soc/esp32p4/register/hw_ver1/soc/io_mux_reg.h:167-170`).
- By default USB-Serial-JTAG (USJ) is on PHY 0 and the full-speed OTG controller is on PHY 1. `usb_wrap_ll_phy_select(hw, 0)` swaps them (`esp_hal_usb/esp32p4/include/hal/usb_wrap_ll.h`).
- On the schematic, block "Full Speed USB" (nets USB1P1_N/P) goes to module pins 42/43 `USB1_P1_N/P`. GPIO26/27 leave the module on pins 45/46. So the connector is not PHY 1.
- The connector enumerates as 303a:1001 with the default mapping.
- Inferred, not read: the trace inside the module, because its sheet is not in the vendor package.

**What ESP-IDF does not do.**
- `usb_phy.c` never calls the PHY select. For the internal PHY it also sets the drive strength of GPIO26/27, not GPIO24/25. DuneOS must do both for PHY 0.
- `usb_new_phy()` selects the high-speed PHY on the P4 in device mode unless the speed is explicitly FULL.
- esp_tinyusb accepts a PHY set up by the caller (`phy.skip_setup`, ESP-IDF USB device guide).
- To confirm by the Builder: how esp_tinyusb 2.2.0 selects the P4's full-speed port, and whether it still asks for high-speed descriptors there.

**The selector survives software resets.**
- It is in `LP_SYS.usb_ctrl`, in the low-power domain.
- `esp_restart()` on the P4 only resets the CPUs (`esp_system/port/soc/esp32p4/system_internal.c`).
- A software core reset resets "the whole digital system except RTC sub-system" (`soc/reset_reasons.h`).
- So neither gives the connector back to USJ: DuneOS must do it. A CPU-only reset also leaves the OTG controller running, so the PC may not notice the restart.

**What the S3 code assumes** (`kernel/duneos_kernel/src/drivers/usb/`):
- `drv_usb.c` includes `soc/rtc_cntl_reg.h`, absent on the P4, and writes `RTC_CNTL_OPTION1_REG` (forced download) and `RTC_CNTL_STORE6_REG` (`usbmode` flag). On the P4, forced download is bit 2 of `LP_SYSTEM_REG_SYS_CTRL_REG`, not bit 0. The ROM uses STORE1 to STORE10, STORE6 included; its header lists no use of STORE11 to STORE15.
- `drv_usb_mtp.c` uses 64-byte packets, which is right for full speed. Its two 512-byte bulk buffers are aligned on 4 bytes. The P4 build has a 64-byte L1 cache line and TinyUSB in DMA mode, so they need cache-line alignment.
- `mtp.c`, `mtp_index.c`, `usb_touch.c` and the logic of `usb_boot_mode.c` are pure and need no change.
- In USB-Serial-JTAG mode ("mode B") an S3 board has no shell. That is not acceptable here (Scope 5).

**A pin conflict.** After the swap, USJ is mapped to GPIO26/27, which this board uses for `/dev/uart1` and, through TX1, the RS-485 driver (`board.yaml`, sheet 5).

**Tooling.**
- `sdtarget.py` and `mtp_libmtp.py` select 303a:4dae and the chip-MAC serial. No change is expected.
- `board_reset.py` waits for the S3's ROM port (303a:0009) after `reboot download`. This board comes back as 303a:1001.
- `recovery_path_error()` already requires `usb_shell` with `restart: always` and `reboot` in flash. It applies as written.
- bspgen limits the CDC transfer to one 64-byte packet only for the S2 and S3 (`USB_FULL_SPEED_CPUS`). A full-speed port on a P4 needs it too, or a 64-byte host write stalls.

**SD.** The card is on SDMMC slot 0. MTP goes through the VFS, so each command keeps the SD command lock and the `sd/xfer` liveness section (`vfs.c`, `sd_transaction_guarded`). The shared-SPI and MSC notes do not apply. The WiFi companion uses slot 1 of the same controller.

**Cost and speed expected.**
- RAM: about 15 KB internal on the S3 (2786 B BSS, 1024 B dataset, 8192 B task stack, 8192 B during an upload), plus the CDC buffers. The Guition had 488091 B free at the prompt.
- Flash: about 14.2 KB for MTP on the S3, plus TinyUSB, not measured. The kernel image is 1001104 B in a 1572864 B partition.
- Speed: full speed caps bulk transfers near 1.2 MB/s. The S3 boards read at 201 to 270 KB/s.

## Scope

1. **Board facts.** `board.yaml` declares `console: none` and `usb:` with `mode: otg`, the S3 boards' VID/PID, `mtp: {backend: sd}`, `cdc: {enabled: true}`, and a new fact naming the full-speed port and PHY 0, each with its source. The "usb otg" line under "Left undeclared" says the high-speed port is unused by decision.
2. **bspgen** validates and emits it (AC2).
3. **Kernel.** TinyUSB CDC + MTP on the full-speed controller through PHY 0, on the S3 code path. Only the register access and PHY switching differ, selected by the board configuration.
4. **Resets.** Every deliberate restart (`reboot`, `reboot download`, `usbmode`, the 1200 and 2400 baud touches, the guards below) detaches from the bus and gives PHY 0 back to USJ first. Early boot restores the default mapping before any other USB action, for the resets no code runs before.
5. **Mode B with a shell.** `usbmode jtag` and the guards reboot into USB-Serial-JTAG with a working shell on 303a:1001. One-shot, as on the S3.
6. **Guards.**
   - *Crash guard, in the shipped kernel:* after two boots in a row that reset within 10 s of TinyUSB taking the PHY, the next boot is mode B. A deliberate restart does not count.
   - *Commissioning build* (`kconfig/sdkconfig.usb-fallback`, opt-in, never shipped): not configured by a host within 30 s, whatever the reason, means reboot into mode B. The low-power watchdog, set to reset the RTC domain, backs it up at 60 s. A second option of that build keeps the device detached on purpose, to prove the fallback.
7. **Profile.** `usb_shell` with `restart: always`; `jtag_shell` kept in flash for mode B.
8. **dbt.** `reboot --download`, `flash kernel` and `system flash` work from the running board with no button.
9. **Documentation** in the same change, and the board runs.

## Acceptance criteria

- [ ] AC1 — **Board facts.** `boards/guition-jc4880p443c/board.yaml` holds Scope 1. `tools/dbt/tests/test_board_facts_cited.py` passes and covers the new keys.
- [ ] AC2 — **bspgen.** A new pytest regenerates into `tmp_path` and checks:
  - the Guition gets `CONFIG_ESP_CONSOLE_NONE=y`, `CONFIG_DUNEOS_DRV_USB_MTP=y`, `CONFIG_DUNEOS_DRV_USB_CDC=y`, `CONFIG_TINYUSB_CDC_ENABLED=y`, `CONFIG_TINYUSB_CDC_EP_BUFSIZE=64`, and the PHY define;
  - bspgen refuses, naming the key: the new key on a cpu other than `esp32p4`; `mode: otg` on an `esp32p4` without it; any value but the full-speed port on PHY 0; another section claiming GPIO24 or GPIO25;
  - every other board's generated files are byte-identical to the base commit.

  `test_high_speed_chip_keeps_the_default` is updated to the per-port rule.
- [ ] AC3 — **Host tests.** `make -C tests/host test` passes, with new cases for:
  - the mode flag on the P4's register, and power-on zeros meaning mode A;
  - the download action using the board's own mask and registers;
  - the crash guard: one short boot gives A, two give B, a deliberate restart in between gives A, a boot over 10 s clears the count;
  - the commissioning decision: configured in time gives no action, else B.

  The existing cases of `test_mtp`, `test_usb_touch` and `test_usb_boot_mode` pass unchanged.
- [ ] AC4 — **Order before a reset.** A pytest over the git index shows that every USB restart path reaches one common function that detaches, restores the PHY and then resets, and that no other call resets the chip from `drivers/usb`.
- [ ] AC5 — **Buffers.** In the Guition kernel ELF, the two MTP bulk buffers are in internal RAM, start on a 64-byte boundary and share no cache line with another object (`nm -S`, recorded in the PR). `docs/dev/usb-mtp.md` states what handles cache maintenance.
- [ ] AC6 — **Kernel builds.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `guition-jc4880p443c`, `m5stack-cardputer`, `lilygo-t-embed-cc1101` and `esp32p4-devkitm`. The Guition image fits its partition; its size before and after is recorded.
- [ ] AC7 — **S3 kernels unchanged.** For the CardPuter and the T-Embed, every loadable section except `.flash.appdesc` has the same SHA-256 as the base commit; commands and digests are in the PR. A differing section is listed with its cause. The `.dap` files of `dbt buildall` are identical, except apps whose source changed.
- [ ] AC8 — **No ABI change.** `DUNEOS_ABI_VERSION` is unchanged. `reboot` and `usbmode` use the two symbols already exported under `CONFIG_DUNEOS_DRV_USB_CDC`.
- [ ] AC9 — **dbt reset path.** Pytests with faked ports show:
  - a CDC board that comes back as 303a:1001 on the same USB port after `reboot download`, or after the 1200 baud touch, is accepted as flashable, with `--after watchdog-reset`;
  - a 303a:1001 device on another USB port is never taken for it;
  - the S3 flow still waits for 303a:0009, and its existing tests pass unmodified.
- [ ] AC10 — **Recovery rule.** `python3 tools/dbt.py system check` passes for the Guition profile. It fails when `usb_shell` loses `restart: always` or `reboot` leaves `apps_flash`. `safe_init_app` returns `usb_shell`.
- [ ] AC11 — **SD target.** Pytests show that a 303a:4dae device whose serial is the one built from its own MAC (the board reports it, there is no fixed serial) is selected with no argument when it is alone, and refused with a list when a second DuneOS board is attached. `sdtarget.py` and `mtp_libmtp.py` are unchanged, or the PR says why.
- [ ] AC12 — **Documentation.**
  - `docs/user/usb-file-transfer.md`: lists the Guition and says which connector (the one used for flashing; the other carries no DuneOS function).
  - `docs/user/flashing.md`: flashing over the same cable, `usbmode jtag`, and the button gesture of Q2.
  - `docs/user/what-is-duneos.md`: no longer names the USB-Serial/JTAG shell as the normal one.
  - `docs/dev/usb-mtp.md`: PHY switching, reset behaviour, guards, measured RAM and speed.
  - `docs/dev/adding-a-board.md`: the `usb` keys.
  - Addenda to ADR 052 and ADR 072, the port inventory (`dbt port-inventory --check` passes), README, ROADMAP and CHANGELOG.
  - `test_wiki_is_product_docs.py` passes.
- [ ] AC13 — **Gates.** After committing, `python3 tools/dbt.py test` passes and the CI test floor is raised by the tests added.
- [ ] AC14 — **Commissioning on the Guition, in this order. A failed stage stops the run.** Find the board by its MAC and USB path, not by its tty name.
  - **B0, before any swap.** Record `free`, `BootStackPeak`, and the state of eFuse `USB_PHY_SEL`, printed once by the kernel (expected 0).
  - **B1, forced failure.** Commissioning build kept detached: 303a:1001 leaves the PC, then returns within 60 s with a shell prompt, and `klog` gives the reason. Repeat with the software timer off: the watchdog brings it back within 120 s. `dbt` can reflash after each.
  - **B2, commissioning build.** The PC sees one device, 303a:4dae "DuneOS Storage", the serial built from the board's own MAC, 12 Mb/s, with a CDC port. `usb_shell` answers.
  - **B3, ways back.** `usbmode jtag` gives a shell on 303a:1001, and `reboot` then returns to 303a:4dae. `dbt reboot --download` works through the shell, then through the 1200 baud touch with `usb_shell` stopped. `dbt flash kernel` and `dbt system flash` each complete, and the board returns to 303a:4dae by itself.
  - **B4, shipped build.** Ten `reboot` in a row and one restart from a panic each re-enumerate and reach the prompt within 30 s. The boot-stack peak is recorded in `test_main_task_stack_floor.py`, with at least 844 B free.
- [ ] AC15 — **Functional run on the Guition**, headless, transcript recorded. `tests/board/guition-usb.yaml` holds the shell side.
  - **R1.** With no argument and no other DuneOS board visible to libmtp, `dbt deploy` and a complete `dbt system deploy` find the board and end with `0 failed`. A second deploy skips the unchanged files.
  - **R2.** A 20 MiB file copied both ways has the same SHA-256. Write is at least 150 KB/s and read at least 200 KB/s; both figures are recorded.
  - **R3.** During the copy, the board lists `/sd`, writes and reads back a file, launches an app from the card and runs `iw scan`. No SD error, watchdog or liveness reset.
  - **R4, interrupted copy.** (a) The PC client is killed; (b) a USB reset is sent to the device; (c) the board is rebooted, each in the middle of an upload. Each time the shell answers, the device enumerates, and the same file then copies with a matching SHA-256. Any partial file left behind is recorded.
  - **R5.** `cat` of a file over 64 KB on the shell, during a copy, is complete. A host write of exactly 64 bytes is echoed at once.
  - **R6.** `/dev/uart1` opens and accepts a write in mode A, and the USJ pad on GPIO26/27 reads as disabled.
  - **R7.** Free internal RAM is recorded idle, with a session open and during an upload, and `ram_budget.yaml` is updated.
- [ ] AC16 — **Regression on the CardPuter and the T-Embed**, kernel and sysbin from the branch, headless: 303a:4dae enumerates; `tests/board/smoke.yaml` passes; a 5 MiB file copies both ways with a matching SHA-256; `dbt reboot --download` then a flash works; `usbmode jtag` then a restart returns to normal; three reboots with a clean `klog`.

## Out of scope

- The high-speed connector and controller. Its cable gives power only.
- `usb.msc` on this board: the raw-sector path is written and tested for a shared SPI bus, so it is not free.
- MTP renames, events and object properties; a Windows MTP backend for `dbt`.
- A larger transfer buffer or other MTP protocol changes.
- A shell in mode B on the S3 boards.
- `managed_components/`, bspgen-generated files, `abi.h`, and any board other than the Guition.

## Risks

- **Stranding the board.** If the PHY is not given back and no guard fires, the PC sees nothing. Only RESET or a complete power cut, battery included, restores it. B1 proves the guards before anything depends on them, but B1 is itself the first swap.
- **The guards rest on documented behaviour not measured here:** the STORE11-15 registers surviving a software reset, and the low-power watchdog clearing the PHY selector.
- **Forced download on the P4.** esptool clears that bit on the S3 only. Used here, it could keep the board in the ROM after a flash (Q1).
- **Restart not seen by the PC.** A CPU-only reset is short and leaves the controller running. Without a deliberate detach the PC keeps a dead device (B4).
- **UART1 and RS-485.** USJ left active on GPIO26/27 would drive the port, and could send noise on the RS-485 pair.
- **Cache and DMA.** A misaligned buffer corrupts data silently. AC5 and the checksums of R2 are the checks.
- **Boot stack.** TinyUSB starts on the boot stack of a board that has 1816 B free (peak 3816 of 5632). A new peak may require raising `main_task_stack`.
- **An app fault reboots this board** (no crash containment on RISC-V, ADR 072). An app that crashes at every boot also triggers the crash guard and lands in mode B. That is acceptable, and `klog` must say so.
- **Console slot.** A USJ console beside `console: none` may take the last of the 4 `esp_vfs` entries, and running out aborts the boot (`sdkconfig.defaults`, `test_esp_vfs_allowlist.py`).
- **Logs across a restart.** The klog ring is in ordinary RAM on the P4, so the fallback reason must be carried by the retained flag.
- **S3 bytes.** Moving register code out of `drv_usb.c` can change S3 sections. AC7 detects it and AC16 covers it.
- **WiFi and SD share one controller.** Heavy copies may slow the radio link (R3).

## Open questions

- Q1 — What does `reboot download` do on this board?
  - (a) Restart into mode B, where esptool resets the chip into download by itself, as at every flash today.
  - (b) Set the ROM's forced-download bit, as on the S3.

  Default: (a). It is the state every flash of this board already uses, and nothing persistent can trap the board in the ROM.
- Q2 — Are BOOT and RESET reachable on the owner's cased unit (`_Y`)? The schematic shows SW1 = BOOT (GPIO35 to ground) and SW2 = RESET (CHIP_PU). Nothing found shows openings in the shell.
  Default: assume they are not reachable and depend on neither. The page gives the gesture as the last resort, "hold BOOT, press and release RESET, release BOOT", says the buttons are on the circuit board, and says that RESET alone is expected to bring back a normal start.
- Q3 — May stages B1 and B2 run while the owner is away?
  Default: no. Build and pass every gate first, then run them when someone could press RESET or cut the power, even though no action is expected. A stranded board would block all other Guition work.
- Q4 — Should the shipped kernel also fall back when no host configures it in time?
  Default: no. A board started on battery or a charger has no host, and would then show up as the wrong device when plugged into a PC. The crash guard stays; the time limit belongs to the commissioning build.
- Q5 — `console: none`, or keep `console: usb_jtag` beside TinyUSB?
  Default: `none`, as on the S3, with the USJ console brought up only in mode B. If that needs a fifth `esp_vfs` entry, raise `CONFIG_VFS_MAX_COUNT` for this board only.
- Q6 — What happens to an open MTP session when the cable is pulled and the battery keeps the board on? There is no USB supply sensing, so the board may not notice.
  Default: same as the S3 code: the next connection resets the session, and `sd eject` can answer busy until then. Record it as a known limit for all three boards.
- Q7 — Is a real cable pull during a copy required for delivery?
  Default: no. R4 covers it headless. Add one real pull to the owner's next batched bench session.

## Orchestrator notes (2026-12-24)

- The need and the connector are the owner's decision of 2026-12-23. Q1 to Q7 are built with their defaults. Q2 is still unanswered by the owner: keep the default (not reachable, depend on neither).
- **The boards are not available to this cycle.** AC14, AC15, AC16 and R1 to R7 are run later by the orchestrator, B1 and B2 only with the owner present. The cycle never flashes, never opens a serial or MTP port, never calls esptool. These criteria are listed as pending in `project/roadmap/board-runs-pending.md`; the Verifier judges everything else, and that the scripts and builds these runs need exist.
- `.duneos_board` may be changed in this worktree for the kernel builds of AC6 and AC7, one at a time; put `m5stack-cardputer` back at the end. The base commit for AC2 and AC7 is the parent of the commit that adds this spec.
- Because a mistake here can strand the board, the Verifier checks first that every restart path gives the PHY back (Scope 4, AC4) and that both guards arm before the first PHY switch.
- `docs/` is product documentation: no ticket ID, phase or board run in it. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. No worktree or build in /tmp.

## Earlier run

This cycle was cut by a time limit, its work is in the tree. Before anything else read the reports named here and close every finding still open; do not start over.

- .harness/runs/cut-1224-0454/ (builder-1.md builder-2.md verifier-1.md )

## Orchestrator note, 2026-12-24 08:35

The builds of the other boards, the three commissioning variants and the `.dap` comparison are done outside this cycle: read `.harness/runs/orchestrator-builds.md`. They are not to be repeated here. Nothing is known to be missing: the Builder only closes what is still open in the earlier reports, then the Verifier judges. The board runs AC14 to AC16 stay with the orchestrator and the owner.
- .harness/runs/cut-1224-0842/ (builder-1.md builder-2.md builder-3.md verifier-1.md verifier-2.md )

## Board run on the Guition, 2026-12-25 (the fix of the deaf device)

Cause: ESP-IDF's pin functions (`gpio_ll_func_sel()`, `gpio_ll_pullup_dis()`) clear the pad bit of the USB controller their pin number belongs to by default; with the PHYs swapped, configuring UART1 on GPIO26/27 switched off the pad of the OTG controller, and even a microsecond of that is a bus reset. The first fix (write the bits back after the call) failed; the second (no ESP-IDF pin function on GPIO24-27 while the PHYs are swapped, `hal_usb_pin.c`) passed:

- 31 shell commands answered out of 31 over two runs of 90 s (commissioning kernel);
- on the shipped kernel: `usbmode jtag` and back; download mode by the shell and by the 1200 baud touch; `flash` and `system flash` from the running board; ten reboots (6 to 15 s each); a 20 MiB file equal both ways at 392 to 397 KB/s; three uploads cut in three ways; 508 files deployed with 0 failed; 0 alarm.

The low-power watchdog fired at 131 s instead of 60 s because the hardware multiplies stage 0 by `2 << EFUSE_WDT_DELAY_SEL`; the arming now divides by it.
