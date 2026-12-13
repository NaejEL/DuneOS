Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/serial_ports.py, tools/dbt/flashimg.py, tools/dbt/kernel.py, tools/dbt/system.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/tests/**, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md
Depends on: SPEC-dbt-flash-01-rom-port
Priority: 1

# SPEC — DBT-FLASH-02: never flash the wrong board, survive ROM re-enumeration

## Context

The board run of DBT-FLASH-01 (main 4868b72) found two defects in the shared port resolver (`tools/dbt/serial_ports.py`) and the `system flash` path.

1. **Wrong board (safety).** The CardPuter was running DuneOS (TinyUSB CDC 303a:4dae) and `.duneos_port` named it. The T-Embed (USB-Serial-JTAG 303a:1001) was attached too. `resolve_port` found the configured port, saw it was `duneos-cdc`, and fell through to `_detect`, which prefers any JTAG device. `system flash` aimed the read and the write at the T-Embed, which would have written the CardPuter image onto the T-Embed. `flash kernel` uses the same resolver (`kernel.py`). The same fall-through applies to a configured port that is listed but not flashable for another reason.
2. **ROM re-enumeration race.** From ROM download mode (303a:0009), `system flash` first runs a staleness read (`read_flash … --before no-reset --after no-reset`). When that esptool process exits, the ROM device drops off USB and comes back about 0.5 s later. The write starts inside that gap and fails with `Could not open … No such file or directory` (esptool exit 2). This failed in 3 out of 3 runs. Running the logged write command by hand afterwards worked every time.

## Scope

- A configured port (`.duneos_port` or `DUNEOS_PORT`) that is listed and is a running DuneOS CDC is **refused** with the existing `reboot download` message. The resolver never swaps it for another attached device. Only a configured port that is **absent** from the listing falls through to detection. That is the stale-ACM case DBT-FLASH-01 exists for.
- In detection, a running DuneOS CDC that is attached while no ROM device is attached also refuses when a JTAG device is present. This is ambiguous: the user may mean either board. The refusal message names both devices and tells the user to pass `--port` or to `reboot download` the CDC board.
- After any esptool call on a ROM-class port that is followed by another esptool call in the same command, wait until the device path exists again and can be opened. Poll every 100 ms with a 5 s bound. Then start the next call. On timeout, report the port and stop with a non-zero exit. Never write to a guessed path.
- Host tests for each case above, using fake port listings and a fake esptool (`DUNEOS_ESPTOOL` hook or a monkeypatched runner). No test opens a real port.

## Acceptance criteria

1. Configured port = listed DuneOS CDC and a JTAG device also attached → refusal, no esptool call. Same for `flash kernel` and `system flash`.
2. Configured port = listed DuneOS CDC, nothing else attached → refusal (unchanged).
3. Configured port absent, one ROM device attached → that ROM device is picked (unchanged DBT-FLASH-01 behaviour).
4. No configured port, one CDC and one JTAG attached → refusal naming both devices.
5. No configured port, only one JTAG attached → picked (unchanged).
6. ROM-class flash with a read followed by a write: the write starts only after the device path exists again. A test simulates the path vanishing for 0.5 s and asserts that the write runs after it reappears. A test with the path never reappearing asserts a non-zero exit within the bound and no write.
7. `python3 tools/dbt.py test` green. The CI floor in `.github/workflows/ci.yml` is raised by the number of tests added.
8. `docs/dev` (flashing/dbt page) and `docs/user/flashing.md` state the rule: a running DuneOS board is never flashed through its CDC port and never replaced by another attached board.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — CardPuter running DuneOS plus T-Embed attached: `dbt system flash` and `dbt flash kernel` refuse, and nothing is written to the T-Embed. CardPuter in ROM mode (`reboot download`): `dbt system flash` succeeds in 3 out of 3 runs, with a stale and with a matching `.duneos_port`.

## Out of scope

- The Windows `COMn` check (needs a human on Windows).
- Changing `.duneos_port` automatically.

## Risks

- Being too strict breaks single-board flows. Criteria 2, 3 and 5 pin the unchanged paths.

## Open questions

- none
