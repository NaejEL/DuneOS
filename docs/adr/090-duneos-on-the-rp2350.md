# ADR 090 — DuneOS on the RP2350, without an SDK underneath

**Status:** Accepted · 2026-12-26. Builds on [ADR 062](062-native-vfs.md), [ADR 063](063-app-libc-vendored-picolibc.md), [ADR 065](065-sdk-boundary.md) and [ADR 088](088-scheduler-port-armv8m-rp2350.md).

## Decision

1. **One kernel, one source list.** `kernel/dsched_kernel.cmake` reads the same `sources.cmake` files as the ESP-IDF build and hands the list to dbt, which compiles it with the pinned neutral compiler. FreeRTOS's side of the OSAL and FatFS are left out.
2. **`kernel/duneos_posix` is what ESP-IDF brought**: pthreads and semaphores over the OSAL, the clocks, the system calls of PicoLibc, the heap (`lib/heap`, the same as on the Espressif boards, [ADR 008](008-memory-fragmentation.md)). The kernel links the vendored PicoLibc the apps link. `errno` and thread-specific values live with the task.
3. **The kernel runs from flash.** RAM holds the scheduler, the interrupt path and the code that writes the flash. Everything else of the 520 KB is for the kernel's heap and one arena where apps are loaded, code and data together.
4. **A flash write stops both cores**, one 4 KB sector or one 256-byte page at a time: the ROM's functions make the flash unreadable. The other core waits in RAM, called by the second doorbell flag.
5. **Flash: kernel 2 MB, system image 6 MB, `/data` the rest** less the last sector. No partition table of the ROM, no OTP. Images are UF2 files copied to the ROM's USB drive; the zones have the names of the Espressif boards.
6. **A board always comes back to the drive**: `reboot download`, the 1200-baud touch, the BOOT key, and by itself after four failed starts in a row. A fault, a panic or a watchdog bite within 30 seconds is a failure; a power cycle, a `reboot` or the RESET key is not and ends the count.
7. **Arm apps are Thumb-2, hard float.** The loader applies REL relocations and gives each kernel function an app calls an 8-byte veneer, because a branch from RAM does not reach the flash.
8. **An app that spins does not reset the board**, unlike on the Espressif boards, where the task watchdog does after 5 seconds. Apps and their threads run at one level, in turns; the heartbeat that feeds the watchdog, the supervisor and USB run above it. A core that stops scheduling is reset within 3 seconds. An app that must not hang declares `wdt_timeout_ms`.
9. **A fault in an app's task ends the app**: the handler sends the task to the supervisor's exit path.
10. **The display is driven by the app**, as on a board without PSRAM, over `/dev/spidev`. The SPI block sends 16-bit words, so an app's pixels leave its memory by DMA without a copy. The launcher gets a back-buffer in its own heap, which it gives back when it starts an app.
11. **The BOOT key is an input.** It shares the flash's chip select: every 15 ms both cores stop for a few microseconds while the line is let go and read.
12. **USB is polled by one task**, the only one that calls TinyUSB; the others talk to it through two rings.

## Proof

`tests/qemu/m33/run_kernel.py` boots this kernel, its loader and its shell on QEMU's one-core and two-core Cortex-M33 machines, over a chip layer of its own. The Espressif images are byte for byte what they were, build stamp apart.

## Left out for now

The SD card, sleep, and tasks that keep running while the other core writes the flash. A read through a NULL pointer reads the boot ROM, without a fault.
