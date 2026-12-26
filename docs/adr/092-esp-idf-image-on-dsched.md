# ADR 092 — An ESP-IDF image on DuneOS's own scheduler

**Status:** Proposed · 2026-12-26. Builds on [ADR 086](086-own-scheduler-core.md), [ADR 089](089-scheduler-port-lx7-esp32s3.md) and [ADR 050](050-osal-boundary.md).

## Context

The scheduler core runs alone on the ESP32-S3. The whole DuneOS image of that chip still contains ESP-IDF code that calls FreeRTOS: drivers, TinyUSB, lwIP, timers, the C library's locks, the start-up. To run and measure the image on our scheduler before that code is replaced, something has to answer those calls.

## Decision

1. **An adapter, as scaffolding.** A component named `freertos` takes the place of ESP-IDF's, with the same headers, and compiles no line of FreeRTOS's kernel. The DuneOS kernel does not use it: its OSAL goes straight to the scheduler.
2. **The list of its callers is a ledger**, `platform/esp_idf/sched/ledger.yaml`: for each library, the calls it makes and what will replace them. Every build prints the count and refuses a new call. The adapter answers nothing else, and goes when the list is empty. The first callers replaced: `esp_timer` is a thin layer over the scheduler's timers, POSIX threads come from `kernel/duneos_posix`, and the C library's locks sit on the scheduler's mutexes.
3. **Chosen by a flag**, `dbt flash kernel --sched dsched` (and `dbt qemu`), in a build directory of its own. FreeRTOS stays the scheduler of every board until the measures and the board runs are good.
4. **The port's vectors own level 1 and the switch, and jump to ESP-IDF's for the rest**: other exceptions, levels 4 and up, debug. ESP-IDF's panic and the kernel's recovery of a crashed app do not change. Handlers written in C get level 1; a request for level 2 or 3 only is refused and named.
5. **No tick.** Each core wakes ten times a second for ESP-IDF's interrupt watchdog, which resets the chip by itself when a core stops. The scheduler uses the two alarms FreeRTOS's tick had, on the clock of `esp_timer`. A periodic tick repairs a lost alarm; here nothing else wakes an idle core, so an alarm set for now is seen to be raised, or asked for again.
6. **A flash write holds the switch on its core and stops the other one in an interrupt**, where ESP-IDF kept a task per core. Interrupts may still wake tasks, so that path is in internal RAM, and the build follows the calls of the linked image to prove it.
7. **ESP-IDF's spinlock and its nesting count per core stay**, for the kernel too: its critical sections nest with the drivers'.
8. **A stack overflow ends the task**, app or not, through the supervisor's handler, instead of a panic.
9. **A panic or a watchdog leaves a record** of both cores in RTC memory, which the next start writes to the log.
10. **A kernel that does not start gives the chip back**: after three failed starts in a row it enters the ROM's download mode. A start fails when a panic or a watchdog ends it, or when no PC could configure the USB device in its first 60 seconds.

## Consequences

- One image, two schedulers to compare at the same commit.
- A function ESP-IDF runs on the other core gets a task made for that call, at the highest level: such calls are rare.
- Point 10 makes a board without a PC enter download mode after three minutes. It is for the trial and has to change before a board gets this scheduler by default.

## Proof

On the PC: one test of FreeRTOS's API runs on upstream FreeRTOS and on the adapter, and the OSAL suite runs through FreeRTOS's backend over the adapter. On QEMU's two cores: the boot payloads, a shell session, and the OSAL suite inside the full image.
