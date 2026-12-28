# ADR 076 — Companion firmware: a catalogue, a `/dev/companion<N>` node, and `companion` in userspace

**Status:** Proposed · 2026-12-19 — accepted once the Guition JC4880P443C board run of its first update passes (R2-R4; R6-R8 are the owner's).

## Context

The Guition JC4880P443C's radio is an ESP32-C6 running Espressif's esp_hosted slave. The host side is pinned at 2.11.7 (PORT-P4-05); the board ships with a slave 2.3.x that is known to answer the host. Nothing in DuneOS knew which firmware a companion chip ran, which one it should run, how to change it, or what to do when the change fails. The same question returns with the STM32WB BLE stack of the Flipper Zero port and with any board whose radio is a second ESP32.

## Decision

1. **A board declares its companion chips** (`companions:` in `board.yaml`): `id`, `chip`, `role`, `transport`, `update` (the backend), `image` (a catalogue id), `version` (the pinned one), and an optional `max_size`. bspgen refuses an unknown key, a hosted WiFi board with no entry, an image the catalogue does not carry (or only plans), a chip the image is not for, and a version that differs from the catalogue's. Every `board.yaml` line cites its source.
2. **`firmware/catalogue.yaml` is the one list of images**, shipped or planned. A shipped entry has a build recipe or a blob source, a licence, a notice, the host components it must equal, a sha256 and size, `min_running_version`, and a `recovery` class. A blob (ST's wireless stack, SLA0048) is never vendored: only its hash is pinned and the user fetches it. The C6 image is rebuilt from the unmodified Apache-2.0 `slave/` of the `espressif/esp_hosted` package by `dbt companion build`; its hash is in the catalogue and a second build on the same machine matched it. A drift guard (`test_companion_pins.py`) keeps the five places the version is written equal: the host component pin, the board, the recipe, the catalogue entry and the host version it records.
3. **The kernel is transport and facts** (ADR 009). `/dev/companion<N>` (one node per declared companion, `DUNEOS_DRIVER_REGISTER`) reports the chip, the pinned and running versions and a verdict, and carries the update as `UPDATE_BEGIN`, `write()`, `UPDATE_END`, `UPDATE_ACTIVATE`, `UPDATE_ABORT` and `RESET`. Backends sit behind `hal_companion.h`; the first is esp_hosted's OTA RPCs (`arch/xtensa_esp32s3/hal/hal_companion_hosted.c`). The protocol state machine (`companion_core.c`) is pure and host-tested: an out-of-order call sends nothing, one opener may update, writes go in chunks of at most 1500 bytes, and every elementary backend call runs inside its own `liveness_guard` section with a named budget (BRICK-01), never the whole update. The node needs the new permission bit `DUNEOS_PERM_FIRMWARE` (13), asked at call time like the other device bits (ADR 047); a new bit needs no ABI bump because it adds no export and changes no struct.
4. **Policy is a bin.** `companion` (`list`, `check`, `update <id>`) decides and the kernel obeys. It sends an image only when it is the catalogue's (chip id in the image header, sha256 and size, the version equal to the pinned one), fits the slot, and the running version is not equal (nothing to do), not older than `min_running_version` and not newer (a downgrade). `--force --reason "<why>"` lifts exactly two refusals, a downgrade and a chip whose `recovery` is `none`; it never lifts a wrong chip, hash or version. A battery board refuses below 30 % or when the level is unreadable. Nothing is sent without a typed yes (or `--yes`, which the PC side passes only after its own typed confirmation of the companion id). The image is read twice: hashed to check it, and hashed again while it is streamed; a mismatch aborts and never sends END. `companion` stops `wifi_daemon` (the update shares the link), writes a forced apply to klog and `/sd/var/log/companion.log`, and restarts the board after a write so the slave and the host resynchronise; the next boot's `companion check` reports whether the update took.
5. **The PC drives the board, not the chip.** `dbt companion update <id> --usb <port>` runs `companion update --dry-run`, asks the person to type the companion id, runs `companion update --yes`, waits for the reboot and succeeds only when the companion reports the pinned version. `dbt companion list` shows what the board says; `dbt companion build` makes the image. `dbt system deploy` puts the catalogue and image on the SD card, and the flash image carries them under `/lib/firmware/`, so the update works over USB from the PC alone on a board whose card is empty.

## Backends

| Backend | Chip | Status | Update path | Recovery |
| --- | --- | --- | --- | --- |
| `esp_hosted_ota` | ESP32-C6 on the Guition | shipped | OTA begin/write/end (and activate for a slave from 2.6.0) over the SDIO link; there is no abort RPC, an interrupted update is repeated from BEGIN | `physical`: the C6's UART ROM bootloader, a wire and esptool |
| `st_fus` | STM32WB55 (Flipper port) | planned | the Firmware Upgrade Service over the radio coprocessor's IPCC; the stack binary is ST's, fetched by the user | `automatic`: the FUS survives a failed install |
| `esp_rom_uart` | a second ESP32 on a UART | planned | the ROM bootloader's serial protocol | `automatic`: the ROM cannot be overwritten |

## Recovery classes

`none` has no way back: a failed update bricks the chip, so `companion` refuses it without `--force --reason`. `physical` needs a person with a tool on the board. `automatic` is recovered by the chip's own boot ROM. The C6's class is `physical` and it is the honest one: a slave that boots but never answers on SDIO stays active, because the esp_hosted OTA has no rollback to a previous image on the host's request. The C6's boot-strap pin for the ROM bootloader is a single wire on the board; two sources disagree about which pin and the board has not been opened to check, so the documentation says so rather than naming one.

## Consequences

- A companion update is an explicit, logged act of a person; boot never updates anything.
- Xtensa kernels, apps and sysbin images are byte-identical to `main`: the driver, the bit and the bin are behind `CONFIG_DUNEOS_DRV_COMPANION`, which only the Guition enables.
- The Guition carries the C6 image in its flash image too, so its sysbin partition is 3 MiB (`sysbin_size_kb: 3072` in `board.yaml`, an optional key; every other board keeps 1 MiB). The partition table moves: reflash the board once.
- Adding a companion backend is one `hal_companion_*.c`, a `backend` name in `board_facts.COMPANION_BACKENDS` and a catalogue entry; the node, `companion` and the PC flow do not change.
- The C6 slave 2.3.2 that ships on the board restarts the chip five seconds after OTA END and has no activate step; a newer slave does need activate. The driver decides from the running version it read at BEGIN, and an unreadable version sends no activate.

## Alternatives considered

- **Update at boot when the versions differ.** Refused: an update that fails halfway bricks a board nobody is looking at. It is an act, not a side effect.
- **The kernel decides policy.** Refused (ADR 009): downgrade rules, battery thresholds and confirmation change faster than a kernel and must not cost a reflash.
- **Vendor the slave binary.** Refused: a binary in git cannot be audited against its source. The recipe is committed, the image is rebuilt and its hash is pinned.
- **One ioctl that takes the whole image.** Refused: no buffer sized from file content (MEM-01), and a hash of what was sent needs the stream.

## Addendum — ESP-IDF 6.1.1 (2026-12)

The companion image stays built with ESP-IDF 6.0.1, the version its `dependencies.lock` and the catalogue hash record. `recipe.yaml` names it (`idf: 6.0.1`) and `dbt companion build` refuses any other tree before it fetches anything. The host side, `esp_hosted` 2.11.7, stays pinned and talks to the 2.3.2 firmware the board ships with.

## Addendum — the host without esp_hosted (2026-12-27)

Sentences above no longer hold, the pins of the host side included. The host side is not `esp_hosted` any more: `src/drivers/net/hosted` speaks to the companion's firmware itself (ADR 013), so nothing of 2.11.7 is pinned or linked, and the firmware is unchanged. The backend of `/dev/companion<N>` is `kernel/duneos_kernel/src/drivers/net/hosted/hal_companion_hosted.c`. With the host component gone, the drift guard keeps the four places `test_companion_pins.py` names equal.
