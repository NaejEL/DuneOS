Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/esp_usb_otg.py, tools/dbt/flashimg.py, tools/dbt/kernel.py, tools/dbt/setup.py, tools/dbt/cli.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/serial_ports.py, tools/dbt/tests/**, docs/dev/build-and-flash.md, docs/dev/dbt/**, docs/user/flashing.md, docs/dev/adding-an-architecture.md, ROADMAP.md, CHANGELOG.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: none
Priority: 3

# SPEC — DBT-FLASH-01: flash through whatever port the board enumerates as

## Context

On the 2026-12-13 board run, `python tools/dbt.py system flash` failed on the M5Stack CardPuter (`console: none`, DuneOS TinyUSB CDC at VID:PID 303a:4dae, `drv_usb.c:71`). After `reboot download` the chip re-enumerates as the ESP32-S3 ROM download port on a different `/dev/ttyACM*`, and ACM numbers shift on every reboot, so `.duneos_port` goes stale.

The logged write was `esptool --port /dev/ttyACM1 --baud 460800 write_flash …` with **no** `--before/--after`, and it exited 2. The staleness read that runs first (`warn_if_kernel_is_stale` → `_device_kernel_version`, `flashimg.py:145-194`) had already failed with "port busy". Running the logged command by hand with `--before no-reset --after watchdog-reset` worked. `dbt flash kernel` on the same board did pass those flags (`m_kflash.log`).

State on `main`:
- Two different port resolutions. `flash kernel` uses `setup.ensure_port()` (`.duneos_port` only, otherwise an interactive prompt). `system flash` uses `flashimg._find_port()` (`--port` > `.duneos_port` > `DUNEOS_PORT`).
- ROM-port classification is `esp_usb_otg.is_rom_usb_otg()` (303a:0009 only, via `serial.tools.list_ports.comports()`). Every esptool invocation queries it again: the staleness read, the sysbin write and `flash_kernel`. A lookup that misses (port not yet enumerated, or named through a symlink that list_ports does not report) silently yields no flags.
- 303a:1001 is the USB-Serial-JTAG console (T-Embed, `console: usb_jtag`). There, esptool's default DTR/RTS reset works (`t_sflash_def.log`).
- `tools/dbt/tests/test_esp_usb_otg.py` already fakes `_comports`.

## Scope

- One pure port-resolution function shared by `flash kernel`, `system flash` and the staleness read. It takes the list of port records (device, vid, pid, serial, by-id alias if any), the CLI port, `.duneos_port`, `DUNEOS_PORT` and the host OS, and returns the device to use, its class (`rom-download` 303a:0009, `usb-serial-jtag` 303a:1001, `duneos-cdc` 303a:4dae, `other`) and the esptool reset flags, or a refusal message.
- Resolution happens once per dbt command. Every esptool call in that command uses the same device and flags.
- If the configured port is absent or is not an Espressif device, auto-detect among the listed ports by VID:PID. A unique ROM download device is preferred. On Linux, when a `/dev/serial/by-id/*` alias exists, it is the path that gets printed and passed. Two or more candidates in the same class means: refuse, list them (device, VID:PID, by-id), and do not invoke esptool.
- If only `duneos-cdc` is present, print a message telling the user to run `reboot download` on the device and retry. esptool is not invoked on the CDC port.
- The staleness read never prevents or breaks the write. If it cannot open the port, it prints one line and the write proceeds.
- Windows `COMn` ports keep working: no by-id, case-insensitive comparison, VID:PID from list_ports.
- Docs: `docs/dev/build-and-flash.md`, `docs/user/flashing.md`, the `.duneos_port` row in `docs/dev/dbt/overview.md`. ROADMAP and CHANGELOG.

## Acceptance criteria

- [ ] AC1 — Fake ports list {303a:4dae on ACM0, 303a:0009 on ACM1}, `.duneos_port` = `/dev/ttyACM0`. The resolver returns ACM1 (or its by-id alias), class `rom-download`, flags `--before no-reset --after watchdog-reset`. Verified by a named pytest in `tools/dbt/tests/`.
- [ ] AC2 — 303a:1001 alone resolves with **no** `--before/--after` (default reset). 303a:4dae alone returns a refusal whose text contains `reboot download`. Verified by named pytests.
- [ ] AC3 — Two 303a:0009 devices, or a configured port missing while two Espressif candidates exist, give a refusal listing both devices with their VID:PID. Verified by a pytest asserting both device names appear and no esptool command was built.
- [ ] AC4 — An explicit `--port` that is listed is used as given, and its flags follow its own VID:PID. A `--port` that is not listed keeps today's behaviour (used as given, no flags). Verified by pytests.
- [ ] AC5 — A Linux fake with a by-id alias whose realpath is the ROM device: the resolver returns the by-id path, and `.duneos_port` holding that by-id path resolves to the same device. Verified by a pytest. The by-id lookup is injected, so no real `/dev` is read.
- [ ] AC6 — With `os.name == "nt"` faked and ports `COM13` (303a:0009) plus `COM7` (other), `.duneos_port` = `com13` resolves to `COM13` with the ROM flags. Verified by a pytest.
- [ ] AC7 — A fake `subprocess.run` records every esptool argv of one `system flash --no-build` run through `dbt.cli.main([...])` (with `PYTHONPATH=tools`, image creation stubbed). The staleness read and the write carry the same `--port` value and the same `--before`, placed before the subcommand; on a `rom-download` port the read uses `--after no-reset` (a reset would leave download mode before the write) and the write `--after watchdog-reset`. If the staleness read returns non-zero, the write is still issued. Verified by named pytests.
- [ ] AC8 — The same recording through `dbt.cli.main(["flash", "kernel", "--flash-only", ...])` shows `flash kernel` using the shared resolver: ROM-download fake → esptool path with ROM flags; USB-Serial-JTAG fake → the idf.py path, unchanged. Verified by a named pytest.
- [ ] AC9 — No test invokes `tools/dbt.py`, opens a gitignored path or needs hardware or pyserial at runtime (ports are faked). Verified by the root `conftest.py` guard and by `python -m pytest tools/dbt/tests -q` passing after `git add`.
- [ ] AC10 — The existing `tools/dbt/tests/test_esp_usb_otg.py` cases still pass, or are migrated case for case to the new resolver with the same assertions. Verified by the pytest run.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI. The board run is done afterwards in a grouped hardware session and recorded in the ROADMAP row. It is not an acceptance criterion of the build cycle. The verifier reports it as pending, never as failed.

- [ ] MANUAL (post-merge) — On the M5Stack CardPuter, with `.duneos_port` left at whatever the running OS enumerated as: `reboot download` at the shell, then `python tools/dbt.py system flash` and, after a second `reboot download`, `python tools/dbt.py flash kernel --flash-only`. Both succeed without editing `.duneos_port` and the board boots afterwards. Before `reboot download`, the same commands print the `reboot download` instruction and invoke no esptool. On the LilyGO T-Embed CC1101 (USB-Serial-JTAG), both commands succeed as before with the default reset. If possible, one Windows host flashes either board through `COMn`.

## Out of scope

- Triggering `reboot download` from dbt (e.g. writing to the shell over CDC).
- `dbt monitor` port handling, except that it may reuse the resolver.
- Kernel and firmware USB descriptors (`drv_usb.c`), bspgen and generated files.
- esptool version pinning.
- No kernel or ABI change.

## Risks

- VID:PID assumptions: if a board's ROM enumerates as 303a:1001 when the PHY is left on USB-Serial-JTAG, it is classified `usb-serial-jtag` and gets the default reset, which works there. A board flagged wrongly would fail exactly like today. AC1/AC2 pin the table.
- Auto-detection could flash the wrong board when two are attached. AC3 refuses ambiguity instead of guessing.
- The re-enumeration race: the ROM device may not be listed yet when dbt runs. The refusal message must say so rather than fall back to no flags.
- Regressing Windows (no realpath, no by-id). This is covered by AC6, but only a host run proves it.

## Open questions

- Q1 — The brief names the ROM download device 303a:1001. The code and `m_kflash.log` show 303a:0009 for the CardPuter, and 1001 is the T-Embed's USB-Serial-JTAG console. Options: (a) table as in Scope (0009 = ROM download, needs no-reset; 1001 = default reset); (b) treat both as no-reset.
  Default: (a). The T-Embed flashed with the default reset on 1001 that same day, and 0009 is what worked by hand on the CardPuter.
  Answer: (a). The T-Embed flashed with the default reset on 1001 that same day, and 0009 is what worked by hand on the CardPuter. (default applied automatically)
- Q2 — What should happen to the staleness read? Options: (a) keep it, on the shared resolution, best-effort, never blocking the write; (b) drop it on `rom-download` ports; (c) drop it entirely.
  Default: (a). It exists because a stale kernel cost a debugging session (`flashimg.py:168-180`), and the failure was the separate port lookup, not the read itself.
  Answer: (a). It exists because a stale kernel cost a debugging session (`flashimg.py:168-180`), and the failure was the separate port lookup, not the read itself. (default applied automatically)
- Q3 — Should dbt rewrite `.duneos_port` when it auto-detected a different device?
  Default: no. Print the resolved port and suggest the by-id path. The configured file is not silently mutated, and ACM numbers would make it stale again anyway.
  Answer: no. Print the resolved port and suggest the by-id path. The configured file is not silently mutated, and ACM numbers would make it stale again anyway. (default applied automatically)
- Q4 — Should `flash kernel` gain `--port`, for parity with `system flash`?
  Default: yes. It is the same resolver with the same precedence, and it does not prompt interactively when a unique candidate is found.
  Answer: yes. It is the same resolver with the same precedence, and it does not prompt interactively when a unique candidate is found. (default applied automatically)
- Q5 — When only the DuneOS CDC device is present, should dbt wait for the ROM device to appear or refuse immediately?
  Default: refuse immediately with the `reboot download` instruction. Waiting hides which step the user missed and makes the command's duration unbounded.
  Answer: refuse immediately with the `reboot download` instruction. Waiting hides which step the user missed and makes the command's duration unbounded. (default applied automatically)
