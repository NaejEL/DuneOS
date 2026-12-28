Status: IN PROGRESS (stages 1 to 5 written and tested on the PC; stages 1 to 3 ran on the board; stage 4 is in the tree, off by default, and has not run with a card)
Blocking questions: none
Priority: 3
Files scope: kernel/duneos_kernel/src/drivers/net/hosted/**, kernel/duneos_kernel/src/drivers/hosted_sdio.c, kernel/duneos_kernel/src/drivers/net/hosted_sdmmc.c, kernel/duneos_kernel/src/drivers/sdio_card.c, kernel/duneos_kernel/src/drivers/storage/sd_*.c, kernel/duneos_kernel/include/duneos/hal_companion.h, kernel/duneos_kernel/include/duneos/hal_sdmmc.h, kernel/duneos_kernel/include/duneos/sd_card.h, kernel/duneos_kernel/include/duneos/sd_native.h, kernel/duneos_kernel/include/duneos/sdio_card.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/idf_component.yml, arch/xtensa_esp32s3/hal/*hosted*, arch/xtensa_esp32s3/hal/ll_idf.h, arch/riscv32/arch.cmake, arch/riscv32/hal/hal_sdmmc*.c, arch/riscv32/hal/ll_sdmmc_*.h, arch/riscv32/hal/sd_power_idf.c, boards/guition-jc4880p443c/board.yaml, platform/esp_idf/setup.cmake, platform/esp_idf/duneos_hosted/**, third_party/DEPENDENCIES.yaml, firmware/esp_hosted_slave_c6/README.md, tests/board/wifi-companion.yaml, tests/host/Makefile, tests/host/.gitignore, tests/host/c6_*.h, tests/host/sdmmc_sim*.h, tests/host/sd_native_sim.h, tests/host/hosted_vectors*, tests/host/stubs_hosted/**, tests/host/stubs_sdmmc/**, tests/host/fake_sdmmc/**, tests/host/test_hosted*.c, tests/host/test_wifi_hosted.c, tests/host/test_hal_ll_sdmmc.c, tests/host/test_sd*.c, tools/duneos-bspgen.py, tools/dbt/firmware.py, tools/dbt/magic.py, tools/dbt/net_ram_components.yaml, tools/dbt/toolchain/esp_idf.py, tools/dbt/tests/*.py, docs/adr/013-*.md, docs/adr/072-*.md, docs/adr/076-*.md, docs/adr/078-*.md, docs/dev/adding-a-board.md, project/*.md, project/*.yaml, CHANGELOG.md, NOTICE, ROADMAP.md, specs/SPEC-hosted-own-01.md
Depends on: none to begin. The card's supply stays on ESP-IDF's LDO driver: `ll_ldo.c` is in main, but the LDOs of this chip also feed the flash and the PSRAM, so a driver of our own waits for a proof of its registers (`sd_power_idf.c`)
Delivered when: stages 0 to 4 have their board run

# SPEC — HOSTED-OWN: DuneOS's own host for the WiFi companion of the Guition

## Why

The Guition's radio is an ESP32-C6 behind SDIO. Everything between it and `hal_wifi.h` is Espressif's: `esp_hosted` 2.11.7, `esp_wifi_remote`, `esp_event`, `esp_netif`, `protobuf-c` and the SDMMC host. It is written on FreeRTOS. Once the rest of ESP-IDF is gone, this is what is left on that board.

It costs, in the Guition image of 0f29b9f6b (link map): 158 KB of flash for `esp_hosted`, 41 KB for the SDMMC host and its protocol, 6 KB for `esp_event`, `esp_netif` and `console`: **205 KB of an image of 989 KB**. Its six tasks have 28.7 KB of stack in internal RAM, and `esp_event` 2.3 KB more.

The C6 keeps Espressif's firmware: FreeRTOS and the closed radio library stay, in the other chip.

## What the C6 speaks

Read in the sources: firmware 2.3.2 (commit ddf88781 of `espressif/esp-hosted-mcu`) and host 2.11.7 (the registry's package). Both can be used under Apache-2.0. Our code would be new; only the numbers of the messages and fields come from their `.proto`, which NOTICE would say.

**The link.** SDIO function 1, 4 lines at 40 MHz, blocks of 512 bytes. A frame goes to or comes from the address `0x1F800 - length` with CMD53. Five registers do the rest:

| Register (function 1) | Use |
| --- | --- |
| 0x44, bits 16-27 | receive buffers the C6 has loaded since its start, modulo 4096: our credit to send, one per 1536 bytes |
| 0x60, bits 0-19 | bytes the C6 has sent since its start, modulo 2^20: how much to read |
| 0x50, 0xD4 | interrupts raised, interrupts to clear: 23 a new packet, 7 stop sending WiFi frames, 6 go on |
| 0x8C | ours to the C6: bit 0 open the data path, 1 close it, 2 reset, 3 and 4 host asleep and awake |

The C6 interrupts on DAT1. One read may bring several frames end to end.

**The frame.** 12 bytes, then at most 1524: interface (station 1, access point 2, control 3, Bluetooth 4, private 5), flags, length, offset, checksum (off in this firmware; SDIO's own CRC protects the data), sequence, Bluetooth packet type. Station and access point frames are plain Ethernet; Bluetooth ones are raw HCI.

**The start.** GPIO54 resets the C6. Once the data path is open, it sends its chip, its capabilities (0x0d here: WiFi, and BLE over SDIO), its queue sizes and its version; we answer with the marks of its flow control.

**Control.** Interface 3 carries a short envelope (`RPCRsp` or `RPCEvt`), then one protobuf message: type, number, a request number that the answer repeats, a body. `hal_wifi.h` needs 19 of the 66 requests this firmware knows, 3 more for the firmware update, and 7 events.

**It has only grown.** The frame, the registers and the 199 definitions of 2.3.2 are all in 2.11.7 unchanged, but for one added field. A request the C6 does not know gets a clear "not supported".

## The SDMMC controller, one for two chips

Slot 0 is the SD card, slot 1 the C6. Today both go through ESP-IDF's driver, whose only lock is waited for without a limit, and which changes the C6's interrupt enable outside that lock. Two drivers cannot share the controller, so both slots change in one step.

- **`hal_sdmmc.h`, new:** one owner at a time and a bounded wait, as in `hal_spi.h`. It moves one command and its data by DMA, sets a slot's width and clock, and says when slot 1 interrupts. Written on `hal/sdmmc_ll.h` (56 inline functions of ESP-IDF).
- **The SD card:** `sd_card.c` keeps reading, writing, retries and errors. It gains the identification of a card in SD mode, and `duneos_sd_host_t` a second implementation beside `sd_spi.c`.
- **Sharing.** One SD operation is 64 sectors, 3.3 ms at 20 MHz on 4 lines: the C6 waits at most that long. But a card that is storing can be busy for 250 ms: that wait must give the controller back, which `sd_card.c` does not do today.

## Stages

Sizes are estimates in lines of C, tests apart. Each stage is usable and is merged after its board run.

| # | Stage | Size | On the PC | On the board |
| --- | --- | --- | --- | --- |
| 0 | A check image of today's stack writes each SDIO transfer to a file: start, scan, connection, download, access point. Figures of today: KB/s both ways, free RAM. A test network only: the captures hold its name and key | 150 | the captures read back | one run |
| 1 | Frames, envelope, protobuf (a small encoder and decoder of ours), requests and events | 800 | all of it: the captures decoded and encoded again; our messages read by Espressif's own decoder, theirs by ours; damaged input under asan and the fuzzer | none |
| 2 | The link: counters, credits, flow control, reset, one task in place of six; over ESP-IDF's SDMMC host for now, behind 80 lines that stage 4 deletes | 550 | a simulated C6: registers that wrap, late or lost interrupts, no credit, a cut frame, a C6 that resets or falls silent | with stage 3 |
| 3 | `hal_wifi_hosted.c` and the firmware update on it. `esp_hosted`, `esp_wifi_remote`, `esp_event` and `esp_netif` leave the image | 600 | the simulated C6 answers a scan, a connection, a refusal, a disconnection | station, scan, survey, both ways for an hour, the figures of stage 0 again. The update path is only read (version) |
| 4 | `hal_sdmmc` and both slots on it. ESP-IDF's SDMMC host leaves the image | 1100 | a simulated controller and card, as for SPI: cut transfers, both slots at once | SD scripts, WiFi, then both together for an hour; captures and photos on the card |
| 5 | The access point, which the protocol has and DuneOS refuses today | 200 | simulated C6 | a phone joins |

About 3400 lines, and 1800 of tests; the parts of `esp_hosted` that do this have over 9000, generated code apart. Expected at the end: about 25 KB of flash instead of 205, and one task of 4 KB instead of 31 KB of stacks. **These are estimates; stage 3 measures them.**

**What the PC cannot prove:** the timing at 40 MHz, the DMA against the P4's data cache (where TinyUSB had its fault), the interrupt on DAT1 while the card is in use, the real C6 under load.

**Risk to the C6: low.** No stage writes its flash, and it is reset at each boot today as well. We send only messages of the shapes Espressif's host sends: by its source, this firmware would crash on a scan configuration without its times.

## What is lost, what is gained

| Function | Today | Own host, C6 on 2.3.2 | Would need a newer C6 firmware |
| --- | --- | --- | --- |
| Station: WPA2, scan, survey | yes | yes | no |
| Station: WPA3 | in the protocol, never tried | the same | no |
| Station: 802.1X (enterprise) | no | no | yes: 2.11.7, with an option that is off by default |
| Access point; station and access point | refused by DuneOS | stage 5 | no |
| Access point: WPA3, protected management frames | refused | in the protocol; the firmware's build decides, to be tried | perhaps |
| Monitor mode, raw 802.11 frames | no | no | **no published version has them, 3.1.0 included**: a modified firmware |
| WiFi power save | in the protocol, not used | one request more | no |
| The P4 asleep, woken by WiFi | no | no | yes, and it is off in Espressif's default build |
| BLE | no | the frames are ready (raw HCI); DuneOS has no Bluetooth host, a project of its own | no |
| Update of the C6 | yes, as an act of a person | the same three requests | no |
| Later fixes of the host side | Espressif's | ours | - |

## Does it free us from updating the C6?

**Yes, for everything the board does today.** Espressif's host warns because 2.11.7 may ask for things 2.3.2 does not have. Ours asks only for what 2.3.2 has, so it should speak to the firmwares from 2.3.2 to 2.11.7 alike.

- Reasons to update remain: security fixes in the radio library and in WPA, and enterprise networks. That stays an act of the owner, with a backup and a written yes.
- **A firmware 3.x is another matter:** Espressif says a 2.x host does not work with it, and ours would speak the 2.x protocol.

## Alternatives

- **Keep `esp_hosted`, replace only its layer for tasks and queues** (about 800 lines). No FreeRTOS call left, but the 158 KB, the tasks and ESP-IDF's types stay: an adapter, not a removal.
- **Our own firmware in the C6.** Monitor mode and raw frames, but a mistake needs a wire on the C6. Not before the host is ours.
- **Do nothing.** ESP-IDF and FreeRTOS stay in the Guition's build for its radio alone.

## Answers (2026-12-27)

- **Do we do it?** Yes, stages 0 to 3 now, stage 4 once `ll_ldo.c` is in main.
- **The access point:** its messages, the HAL calls and the simulated C6 have it; its board run comes after the station's.
- **The test network:** offered by the KinCony or the Core, a made-up name and a random passphrase. A capture never enters git before it is scrubbed.
- **2026-12-28, where the stages are:** the code of stages 4 and 5 is in the tree with the first three. Stage 4 is off by default (`DUNEOS_HAL_SDMMC_BACKEND` at configure). Its gate is no longer the arrival of `ll_ldo.c`, which is in main: the card's supply stays on ESP-IDF's LDO driver until the registers of our own are proven, and switching the stage on stays the owner's decision.
