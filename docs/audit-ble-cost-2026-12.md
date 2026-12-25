# BLE cost audit — internal heap and static image (CardPuter, T-Embed, December 2026)

BLE-01 ([spec](../specs/SPEC-ble-01-measure-ble-cost.md)). What the BT controller
and the NimBLE host cost in internal RAM, measured before any board is promised
BLE. [ADR 048](adr/048-ble-board-scope.md) reads the result: its rule is bound
to row 8 of the results table below.

Nothing here ships. BT is compiled only into an opt-in measurement build; the
default build of every board is unchanged (§4).

**The measurement build has been removed from the tree.** The overlay
`sdkconfig.ble-probe`, the probe (`kernel/duneos_kernel/src/diag/ble_probe.c`,
`ble_probe_model.c`, `ble_probe_model.h`), its Kconfig options and the
`DUNEOS_BLE_PROBE` environment variable are gone, and the figures below are the
record. The last commit that holds the build is
`61dfe079fbd4e4171ee22272d5febe2632c7ad6b`: check it out to measure again
(`git show 61dfe079fbd4:sdkconfig.ble-probe`). Sections 1 and 2 describe that
build as it was.

## 1. The measurement build

The root `CMakeLists.txt` appends `sdkconfig.ble-probe` to `SDKCONFIG_DEFAULTS`,
after `sdkconfig.defaults` and the board fragment, when the environment holds
`DUNEOS_BLE_PROBE=1` (any value other than empty or `0`). The kernel component
reads the same variable to add `bt` to its REQUIRES, since `CONFIG_*` is empty
in ESP-IDF's requirements phase and the environment is not.

The fragment, verbatim (`sdkconfig.ble-probe`):

```text
# BLE-01 measurement build overlay — NOT a shipped configuration.
# Applied after sdkconfig.defaults and the board fragment only when
# DUNEOS_BLE_PROBE=1 is set (root CMakeLists.txt). Procedure and results:
# docs/audit-ble-cost-2026-12.md, which quotes this file verbatim.

# Controller + NimBLE host, BLE only, ESP-IDF default allocation (Q5).
CONFIG_BT_ENABLED=y
CONFIG_BT_CONTROLLER_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y

# Observer/central only: the scan family BLE-01 gates (Q2).
CONFIG_BT_NIMBLE_ROLE_CENTRAL=y
CONFIG_BT_NIMBLE_ROLE_OBSERVER=y
# CONFIG_BT_NIMBLE_ROLE_PERIPHERAL is not set
# CONFIG_BT_NIMBLE_ROLE_BROADCASTER is not set

# WiFi + BT coexistence, pinned so the "WiFi associated" rows are comparable.
CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y

CONFIG_DUNEOS_DIAG_BLE_PROBE=y
CONFIG_DUNEOS_DIAG_BLE_PROBE_DELAY_S=60
```

Everything else is the ESP-IDF v6.0.1 default, in particular
`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL=y` (allocation in internal RAM on
both boards, including the T-Embed's PSRAM). The resolved `sdkconfig` of the
build directory is the full record of what was measured; keep it with the
figures.

### The probe

`kernel/duneos_kernel/src/diag/ble_probe.c`, compiled only when
`CONFIG_DUNEOS_DIAG_BLE_PROBE=y`. It registers through `DUNEOS_DRIVER_REGISTER`
and only creates its own task (4 KiB stack), so nothing is added to
`main_task`'s depth (LEG-37). That task:

1. waits `CONFIG_DUNEOS_DIAG_BLE_PROBE_DELAY_S` (60 s) after boot;
2. classifies WiFi: `off` (esp_wifi never initialised), `assoc` (initialised
   and holding an IP), or `unassoc` (initialised without an IP — that boot
   fills no cell);
3. reads the heap in each state, 1 s after entering it, with `duneos_meminfo()`
   — the same `internal_free` / `internal_largest` the `free` tool prints:
   - `not-init`: BT compiled, nothing started;
   - `controller`: `esp_bt_controller_init` + `esp_bt_controller_enable(BLE)`;
   - `nimble-scan`: `esp_nimble_init`, host task started, host synced, then a
     passive `ble_gap_disc` running for 5 s;
4. before the controller and the host, refuses to start below 24 KiB free or
   8 KiB largest (`ble_probe_model.h`), so a short heap is recorded, not an
   abort in an `ESP_ERROR_CHECK`/NimBLE assert. A failed call ends the run:
   that cell holds `err=<esp_err name> call=<function>`, a refused one
   `err=preflight:<free>/<largest>`, and the later ones the same, marked
   `not-reached`;
5. writes one line per state to klog and to `/run/ble_probe`.

The probe's own task (4 KiB stack + TCB) and semaphore exist in all three of
its rows and not in the default build. Compare "not compiled" with
"compiled, not initialised" with that in mind; the static cost of compiling BT
in is read without it in §3.

## 2. Procedure

Per board (`m5stack-cardputer`, then `lilygo-t-embed-cc1101`), from the repo
root, with the ESP-IDF v6.0.1 environment exported (on Windows: PowerShell,
`$env:DUNEOS_BLE_PROBE = "1"` instead of the `VAR=1 cmd` prefix). `<board>` is
the board directory name, `<port>` its serial port.

**Build and flash.**

1. `python tools/duneos-bspgen.py boards/<board>/board.yaml`
2. `echo <board> > .duneos_board`
3. Default build (the "BT not compiled" rows), with `DUNEOS_BLE_PROBE` unset:
   `idf.py -B build-<board> -D SDKCONFIG=build-<board>/sdkconfig build`
4. Measurement build:
   `DUNEOS_BLE_PROBE=1 idf.py -B build-ble-<board> -D SDKCONFIG=build-ble-<board>/sdkconfig build`
5. Check: `grep -E '^CONFIG_BT_ENABLED=y|^CONFIG_BT_NIMBLE_ENABLED=y' build-ble-<board>/sdkconfig`
   prints both lines, and the same grep on `build-<board>/sdkconfig` prints
   neither (it holds `# CONFIG_BT_ENABLED is not set`).
6. Static figures (§3): `idf.py -B <dir> -D SDKCONFIG=<dir>/sdkconfig size` on
   both directories (prefix the measurement one with `DUNEOS_BLE_PROBE=1`).
7. Flash one system image for every boot of the board and keep it: its
   `/init.yaml` must **not** start `wpa_supplicant` (the board's own
   `boards/<board>/init.yaml` does not), and it must ship `wpa_supplicant`, `wpa_cli`, `iw`,
   `free`, `cat` and `klog`. Write its profile name in the results header.
8. Flash a kernel: `idf.py -B <dir> -D SDKCONFIG=<dir>/sdkconfig -p <port> flash`
   (`<dir>` = `build-<board>` for the "not compiled" rows, `build-ble-<board>`
   for the others; prefix the latter with `DUNEOS_BLE_PROBE=1`).

**WiFi.** "WiFi off" boots run with no `/sd/init.yaml`. "WiFi associated"
boots run with an `/sd/init.yaml` that starts `wpa_supplicant`:

```yaml
services:
  - path: /bin/wpa_supplicant.dap
    restart: always
```

and a saved network: on a first boot with that file, add it once with
`wpa_cli add_network`, `set_network`, `select_network` and `save_config` (it persists in
`/data/wpa_supplicant/wpa_supplicant.conf`), then
reboot, so the daemon associates on its own well inside the probe's 60 s.

**Read the figures.** On the shell (`usb_shell`), with no foreground app
launched and nothing typed until the reading:

- "BT not compiled" rows (default kernel): 60 s after boot, run `free` and
  copy `INTERNAL free` and `largest`. For the associated row, check `wpa_cli status`
  shows an IP first.
- The other rows (measurement kernel): 70 s after boot or later,
  `cat /run/ble_probe` (or `klog`). Each boot fills the three rows of
  its WiFi column. A line reading `wifi=unassoc` means WiFi was up without an
  IP: reboot and retry, that boot is not a cell.
- On the measurement kernel, also run `free` and copy the `boot stack` line
  into the results header: it must not be closer to its total than on the
  default kernel (LEG-37).

Write the commit hash (`git rev-parse --short HEAD`) of the tree measured.

## 3. Static image (`idf.py size`, host-side)

Measured on the BLE-01 commit, ESP-IDF v6.0.1. The probe itself is counted
in the "BT compiled" rows. The kernel partition is 1,572,864 B (`duneos-bspgen.py` `_KERNEL_SIZE`).

| Board | Build | DIRAM used | IRAM used | Flash code (.text) | Flash rodata | Code + rodata | `duneos.bin` | Partition free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CardPuter | BT not compiled | 143,572 B | 16,384 B | 756,046 B | 170,576 B | 926,622 B | 1,026,336 B | 35 % |
| CardPuter | BT compiled | 164,332 B | 16,384 B | 898,546 B | 198,396 B | 1,096,942 B | 1,216,544 B | 23 % |
| T-Embed | BT not compiled | 152,332 B | 16,384 B | 741,062 B | 165,548 B | 906,610 B | 1,012,880 B | 36 % |
| T-Embed | BT compiled | 173,064 B | 16,384 B | 883,554 B | 193,392 B | 1,076,946 B | 1,203,088 B | 24 % |

Reading:

- **Compiling BT in costs about 20.7 KiB of DIRAM on both boards** (+20,760 B
  CardPuter, +20,732 B T-Embed), almost all of it `.text` placed in IRAM
  (+18.9 KiB / +18.9 KiB), the rest `.data`/`.bss`. On the S3 that is heap
  lost at boot, before BLE ever starts, on top of the ~193 KiB left on the
  CardPuter (`docs/audit-ram-2026-06.md` §1.1).
- Dedicated IRAM was already full and stays full.
- Flash grows by ~166 KiB of code + rodata; both images still fit the
  1.5 MB partition with ~350 KiB to spare, so the partition is not the limit.

## 4. The default build is untouched

For both boards, from fresh build directories (the equivalent of
`idf.py fullclean`), without `DUNEOS_BLE_PROBE`: the build passes with no
compiler warning, `sdkconfig` holds `# CONFIG_BT_ENABLED is not set`, and
`duneos.map` links no BT or NimBLE symbol. The spec's original draft pattern
`esp_bt_|ble_hs_|nimble` matched 14 lines of that map, all of them
`sdmmc_*enable_hs_mode*` (the substring `ble_hs_` of `enable_hs_`); AC2 therefore
uses the anchored `grep -E` form `(^|[^a-z])(esp_bt_|ble_hs_)|nimble`, which
matches none.

## 5. Results (on hardware — open)

Commit measured: — · System image profile: — · Boot stack (default / BT
kernel): — / —

`internal_free` and `internal_largest` in bytes; a failed cell holds the
`err=` / `call=` of the probe line instead.

| # | Board | BT state | WiFi | internal_free | internal_largest |
| ---: | --- | --- | --- | ---: | ---: |
| 1 | CardPuter | BT not compiled | off | | |
| 2 | CardPuter | BT not compiled | associated | | |
| 3 | CardPuter | BT compiled, not initialised | off | | |
| 4 | CardPuter | BT compiled, not initialised | associated | | |
| 5 | CardPuter | controller enabled | off | | |
| 6 | CardPuter | controller enabled | associated | | |
| 7 | CardPuter | controller + NimBLE host scanning | off | | |
| 8 | CardPuter | controller + NimBLE host scanning | associated | | |
| 9 | T-Embed | BT not compiled | off | | |
| 10 | T-Embed | BT not compiled | associated | | |
| 11 | T-Embed | BT compiled, not initialised | off | | |
| 12 | T-Embed | BT compiled, not initialised | associated | | |
| 13 | T-Embed | controller enabled | off | | |
| 14 | T-Embed | controller enabled | associated | | |
| 15 | T-Embed | controller + NimBLE host scanning | off | | |
| 16 | T-Embed | controller + NimBLE host scanning | associated | | |

## 6. Not covered

- No CI job builds the measurement configuration (spec Q4): the recipe can
  stop compiling unnoticed when ESP-IDF or `sdkconfig.defaults` moves. Rebuild
  it with §2 steps 4-5 before any board run.
- NimBLE allocation in SPIRAM on the T-Embed, and frugal controller/host
  settings in the style of [ADR 030](adr/030-wifi-frugal-memory.md), are
  levers for follow-up work, measured with the same probe.
