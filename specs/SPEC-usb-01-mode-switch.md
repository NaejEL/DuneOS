Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/usb/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/include/duneos/abi.h, main/main.c, apps/system/bin/reboot/**, apps/system/bin/usbmode/**, tools/dbt/tests/**, tests/host/**
Depends on: Phase 26 S3 (ABI 4) — merged
Priority: high (developer-experience: eliminate the manual BOOT/RESET button dance on native-USB boards)

# SPEC-usb-01 — Software USB download-mode entry and USB-mode switch for native-USB boards

## Context
On USB-Serial-JTAG boards (LilyGO T-Embed) esptool's DTR/RTS auto-reset already drops the ROM into download mode, so `dbt flash kernel` just works. On native-USB (TinyUSB OTG) boards (M5Stack CardPuter, enumerating as "DuneOS_Storage" CDC+MSC) the running firmware owns the USB PHY (routed to the OTG controller), so esptool's auto-reset never reaches the ROM and flashing needs a manual G0+RESET; the USB can get stuck mid-flash. The firmware can (1) force the ROM serial-download boot from software and reset, and (2) persist a one-shot flag that makes the next boot decline TinyUSB, leaving the internal PHY on USB-Serial-JTAG (esptool-friendly, no MSC — accepted by the user).

Relevant code (origin/main, post-S3): `kernel/duneos_kernel/src/drivers/usb/drv_usb.c`, `drv_usb_cdc.c`; `kernel/duneos_kernel/src/vfs.c` (`drv_usb_preinit()` called first in `duneos_vfs_init()`); `main/main.c` (`app_main` → `klog_capture_rom_output()` → `duneos_vfs_init()`); `apps/system/bin/reboot/reboot.c` (6-line `esp_restart()` wrapper); `tools/duneos-bspgen.py` (maps `usb.mode` otg→TinyUSB+CDC+MSC, jtag→USB-Serial-JTAG); `boards/m5stack-cardputer/board.yaml` (`usb: {mode: otg, ...}`).

SoC/ROM facts (ESP32-S3, ESP-IDF v6.0.1): `RTC_CNTL_OPTION1_REG` = `DR_REG_RTCCNTL_BASE + 0x12C`, `RTC_CNTL_FORCE_DOWNLOAD_BOOT = BIT(0)` (`soc/esp32s3/register/soc/rtc_cntl_reg.h`); `esp_rom_software_reset_system()` (`esp_rom/include/esp_rom_sys.h`). There is NO public `esp_rom_reboot_download_mode()` in v6.0.1 — the register sequence is the mechanism. RTC retention registers `RTC_CNTL_STORE4..7_REG` survive `esp_restart`/CPU reset but clear on power-on / brownout — this power-on-clear is the un-brick guarantee. Mode B ("Espressif normal") is achieved NOT by hand-programming the PHY selector but simply by NOT bringing up TinyUSB: the internal PHY's reset default is USB-Serial-JTAG, so skipping `drv_usb_preinit()` leaves it there.

## Scope
- **Capability 1 — download-mode entry.** A kernel function `duneos_reboot_download()` sets `RTC_CNTL_FORCE_DOWNLOAD_BOOT` in `RTC_CNTL_OPTION1_REG` then calls `esp_rom_software_reset_system()`. Exposed as a flat symbol in `symbols.c` (like `esp_restart`). The `reboot` command gains a `download` argument that calls it.
- **Capability 2 — USB-mode switch A↔B (one-shot).** A `usbmode jtag|otg` shell command writes a magic token to one RTC retention register and reboots. Early boot (before any USB bring-up) reads the register: if it requests mode B (jtag), it skips `drv_usb_preinit()` (and MSC), leaving the PHY on USB-Serial-JTAG; otherwise normal mode A (TinyUSB OTG, CDC+MSC). The flag is cleared on read, and additionally clears on power-on reset, so a cold power cycle always returns to mode A.
- Both capabilities compiled only under `#ifdef CONFIG_DUNEOS_DRV_USB_CDC` (usb.mode=otg). Privileged register writes live in kernel code; userspace entry points are thin wrappers.
- ABI: a new exported symbol is added → `DUNEOS_ABI_VERSION` 4→5 in `abi.h`.

## Decisions (open questions resolved with planner defaults)
- Q1 → extend `reboot` with a `download` arg (smallest footprint, mirrors the existing `esp_restart` wrapper). A sibling `usbmode` command carries capability 2.
- Q2 → expose the privileged sequence as a flat exported symbol `duneos_reboot_download` in `symbols.c` (matching `esp_restart`), plus the ABI version bump. The mode-flag write is likewise a flat symbol `duneos_usb_set_boot_mode(int mode)`.
- Q3 → use one `RTC_CNTL_STORE`-class register with a magic token (e.g. `RTC_CNTL_STORE6_REG`, token high bits + mode in low bits). Cleared on read; power-on clear is the additional un-brick guarantee.
- Q4 → one spec, two gated capabilities; capability 1 lands with capability 2 in the same change (user chose full scope).
- Q5 → gate on `CONFIG_DUNEOS_DRV_USB_CDC` only; no new board.yaml key.

## Acceptance criteria
- [ ] AC1 — `duneos_reboot_download()` performs the documented sequence (set `RTC_CNTL_FORCE_DOWNLOAD_BOOT` bit in a mocked OPTION1 register, then invoke the reset hook); verified by a host unit test of the pure logic (no ESP-IDF dependency) that asserts bit 0 is set on the mocked register before the reset hook is called.
- [ ] AC2 — The feature compiles only under `#ifdef CONFIG_DUNEOS_DRV_USB_CDC`; verified by `grep` showing the guard around the new kernel code and the two symbol registrations, and by code inspection that no new symbol is referenced on the USB-Serial-JTAG path.
- [ ] AC3 — `reboot download` is accepted by `apps/system/bin/reboot/reboot.c` and dispatches to `duneos_reboot_download()`, while a bare `reboot` (or any other arg) still calls `esp_restart()`; verified by a host unit test of the arg parsing/dispatch, and the command's `duneos.yaml` declaring the needed permission.
- [ ] AC4 — Early boot reads the one-shot USB-mode flag from the chosen RTC retention register BEFORE any USB bring-up and, when it requests mode B, skips `drv_usb_preinit()` (and MSC); verified by code inspection that the read+gate sits ahead of the `drv_usb_preinit()` call in `duneos_vfs_init()`/`main.c`, and by a host unit test of the pure decision function (register value → {bring up TinyUSB | skip}).
- [ ] AC5 — The RTC flag is one-shot: it is cleared after being read (and by design clears on power-on reset), so after it has been consumed the decision function returns "mode A"; verified by a host unit test that the decision function returns mode A once the flag has been consumed, plus a code comment documenting the power-on-clear behaviour.
- [ ] AC6 — `usbmode jtag|otg` writes the correct flag value and reboots; an unknown/missing arg performs NO write and prints usage; verified by a host unit test of its arg→flag mapping and the no-write-on-bad-arg path.
- [ ] AC7 — No download-mode or mode-switch trigger fires from CDC line-state / line-coding callbacks (no 1200-bps-touch / DTR auto-reboot); verified by `grep` showing `drv_usb_cdc.c` callbacks contain no reboot/download/mode-switch call.
- [ ] AC8 — The new exported symbol(s) bump `DUNEOS_ABI_VERSION` in `abi.h` (4→5); verified by diff showing the bump and the symbol table addition in `symbols.c`.
- [ ] AC9 (hardware, manual) — On the CardPuter: after `reboot download`, `esptool --before default_reset ... flash` (or `dbt flash kernel`) completes with no physical G0+RESET; after `usbmode jtag`, the board reboots into USB-Serial-JTAG (esptool auto-reset works, no MSC); a plain cold power cycle returns it to mode A (CDC+MSC "DuneOS_Storage" re-enumerate). Recorded as a manual hardware step, not gated in CI.
- [ ] AC10 — Kernel + apps build clean for both a native-USB board (m5stack-cardputer, usb.mode=otg → feature compiled in) and a USB-Serial-JTAG board (lilygo-t-embed-cc1101, usb.mode=jtag → feature absent); verified in CI (kernel-build + apps-build) and `pytest`/host-test green.

## Out of scope
- Any change to bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`) — edit `board.yaml`/`duneos-bspgen.py` only.
- USB-Serial-JTAG boards' flashing path (T-Embed) — already works; the feature must not compile there.
- Persisting mode B in NVS / across power loss by default (keeps the un-brick guarantee).
- Active hand-programming of `USB_WRAP_PHY_SEL` / `USB_SERIAL_JTAG_PHY_SEL` (mode B = not initialising TinyUSB, leaving the reset default).
- The 1200-bps/DTR auto-trigger (rejected as a default — accidental-reboot risk).
- Flash-partition / OTA changes.

## Risks
- Accidental trigger from a terminal/probe opening the CDC port (DTR/RTS or 1200-baud) — mitigated by making every trigger an explicit typed command (AC7).
- Leaving the board in mode B with no MSC/shell — mitigated by the RTC one-shot that clears on power-on (AC5): a physical reset always restores mode A.
- "USB can get stuck" on OTG→ROM re-enumeration is a host/hardware effect firmware cannot fully control; the mode-B switch (lands on USB-Serial-JTAG) is the more robust "flash just works" path.
- ABI drift if a new symbol lands without the version bump (AC8).
- RTC retention semantics differ by reset cause — the one-shot design must be validated against `esp_reset_reason()` expectations (clears on power-on/brownout, survives `esp_restart`).
