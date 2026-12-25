# SPEC — SD-WAKE-01: bring back an SD card left in the middle of a transfer

Status: APPROVED (owner informed 2026-12-24)
Blocking questions: none
Depends on: none
Files scope: kernel/duneos_kernel/src/sd_wake.c, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/include/duneos/sd_wake.h, tests/host/test_sd_wake.c, tests/host/Makefile, tests/board/sd-wake-01.yaml, docs/adr/055-sd-card-administration.md, docs/user/**, CHANGELOG.md, project/roadmap/board-runs-pending.md, specs/SPEC-sd-wake-01.md
Delivered when: the verifier approves and `tests/board/sd-wake-01.yaml` has run on the CardPuter.

## Context

On 2026-12-24 at 22:40 the CardPuter's SD card stopped answering: `SD mount failed: ESP_ERR_TIMEOUT`, `mount /sd` and `sd remount` say "the card did not answer in time", through four warm reboots. A warm reboot does not cut the card's power, so a card cut in the middle of a block stays there. The T-Embed cannot be powered off without opening it: DuneOS must bring such a card back itself.

## Findings

- ESP-IDF (`sdspi_host.c`, `sdmmc_cmd.c`): the SPI host clocks 80 cycles with chip select high before every CMD0 (`go_idle_clockout`) and sends CMD0 twice. That is all. It never drains a pending data block, never sends CMD12 and never sends the stop token. A card still sending a read block (up to 515 bytes: token, 512 data, 2 CRC; a CMD18 goes on until CMD12) or still waiting for the rest of a write block (then 0xFD for a multi-block write, then busy) ignores a CMD0 whose bytes it takes for data, and every command times out.
- SD specification, SPI mode: a card in a data state answers only CMD12 (read) or the stop token (write); CMD0 is accepted from the idle states only.
- Cause: nothing in the kernel cuts a transfer. Every card command is one `sdspi_host_do_transaction` (a whole block run, CMD12 inside) under the SD command-stream lock, and a stop of an app is a request completed outside kernel calls (ADR 060). `esp_restart()` (the `reboot` command, the liveness guard, the supervisor) does not wait for a command in flight: a reset during one leaves the card cut. A panic or a watchdog reset cannot be helped. The most likely cut on 2026-12-24 is the reset that closing the USB serial port of the killed script gives the chip (DTR/RTS) during a command; the measuring sampler only lengthens commands, it cannot cut one. This is a reading of the code, not a measurement.

## Decision

1. `sd_wake.c` (pure C, no ESP-IDF) runs the recovery over an injected transport (`sd_wake_io_t`: a CS-high clock run and one CS-low transaction). Order: 10 bytes with CS high (80 clocks); two CMD0 that both answer R1 0x01 end it at once (healthy card, fast path); otherwise a drain of 528 bytes of 0xFF with CS low, CMD12, a busy wait (0xFF read back), the stop token 0xFD, a busy wait, then up to 8 CMD0 each preceded by 80 clocks, until R1 is 0x01. Result: 0 (card idle), `-ENODEV` (the line never left 0xFF: no card), `-EIO` (something answered, never idle), `-ETIMEDOUT` (budget exceeded; the sequence's own worst case stays below it). Filler of a cut write block is 0xFF: that block is lost, as it already was.
2. Bound: at most `SD_WAKE_MAX_BYTES` = 40000 bytes clocked, 0.8 s at the 400 kHz init clock; the real worst case is about 26000 bytes (0.53 s: two busy waits of 200 x 64 bytes); a healthy card costs 38 bytes (0.8 ms), an absent one about 1100 bytes (22 ms) if its line floats high.
3. Kernel glue (`vfs.c`, SPI boards only): a temporary SPI device at 400 kHz, mode 0, on the SD's bus with its chip select driven by hand; each step holds the bus (`spi_device_acquire_bus`) so the display and radio of the T-Embed's shared SPI2 cannot interleave, their chip selects are never touched; the whole run holds the SD command-stream lock (1 s wait, skipped on timeout), and each chunk of at most 64 bytes is one liveness section (`sd/wake`). Called before the first command of every mount (boot and `sd remount`), and once more, forced full, after a failed bring-up; the bring-up is retried once only if that second run found a card (`-ENODEV` skips it, so an empty slot costs nothing more than before).
4. Reboot: `duneos_vfs_sd_quiesce()` is a shutdown handler (and is called first by the USB shutdown callback, which does not return): it takes the SD lock with a 300 ms wait, so the command in flight ends, and never gives it back. Skipped when the liveness guard is the one rebooting.
5. SDMMC boards (Guition, 4 bits): no SPI wake. `sdmmc_card_init` starts with CMD0, which native mode accepts from every state, and the slot is rebuilt on each bring-up; the on-chip LDO is not cycled (a power cut is not available on that card path and CMD12 needs the data lines the controller has just reset). Nothing to change there; stated in ADR 055.

## Acceptance criteria

1. Host test: a fake SPI card stuck mid read block, mid multi-block read, mid write block, mid multi-block write and busy is brought to idle (R1 0x01) by `sd_wake_run`, each within `SD_WAKE_MAX_BYTES`.
2. Host test: a healthy card is left idle after at most 64 bytes; an absent card gives `-ENODEV` within the budget and the fake sees no write.
3. Host test: a card that reads 0x00 for ever ends within the budget with `-EIO`.
4. Kernels of the CardPuter, T-Embed, M5 Core and Guition build with 0 warnings; the RAM table does not move beyond the code (no new BSS beyond one pointer).
5. `tests/board/sd-wake-01.yaml` (CardPuter): a mount boots, `sd remount` after `sd eject` works, `klog` shows no `sd/wake` liveness report, and a reboot during a copy leaves `/sd` mountable at the next boot. Pending a board.

## Review addendum 2026-12-24 (third round: the MISO pull-up before the wake, a power-on boot goes on when the line only reads 0x00, `-ETIMEDOUT` to the commands; fake card undriven until CMD0)

## Review addendum 2026-12-24 (second round: `-EBUSY` handled at the mount, the gate judges the last four bytes, the start token is a last resort, the empty slot costs one run)

## Review addendum 2026-12-24 (CHANGES_REQUESTED, all taken)

CMD0 is never sent while the line reads busy (gate, shared 1.02 s busy budget, hard bound 60000 bytes, `-EBUSY`); a first CMD0 that a healthy card misses is not a wake; a CMD24 answered without a token is recovered with a block the CRC rejects; every reset that skips `esp_restart()` quiesces the card and a pytest finds a new one; the quiesce runs once; the select rises with one 0xFF byte before the bus is released; the fake card has CRC16, a stored sector, the 0x0B rejection, CMD0-in-busy counting and a 600 ms and a 1.2 s busy. ADR 055 carries the reasons.
