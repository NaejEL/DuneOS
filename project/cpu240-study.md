# 240 MHz study (MEASURE-01)

Question: does running the ESP32-S3 boards and the M5Stack Core at 240 MHz instead of 160 MHz give the
scheduler and the placement work more room, and what does it cost? This file is the paper side; the numbers
come from board runs that have not happened (`project/latency-ledger.md`, "Procedure" step 5). **It is a
variant for measurement only. Making it the default is the owner's decision.**

## What runs at 160 MHz today

Nothing in the repository sets the CPU frequency: `sdkconfig.defaults` and the generated `sdkconfig.board`
carry no `CPU_FREQ` line, so ESP-IDF's default applies. The built CardPuter configuration reads
`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=160` (checked in `build-m5stack-cardputer.measure/sdkconfig`), and the plain
ESP32 of the M5Stack Core defaults to 160 as well. `sdk/led/README.md` used to say 240 MHz for the S3 boards,
so the cycles-per-pixel columns of its benchmark were 1.5x too low; the table is corrected in this change (the
nanosecond figures were measured and stand). The ESP32-P4 of the Guition runs at its own default and is out
of this trial.

## The variants

| Flag | Overlay | What it sets |
|---|---|---|
| `--cpu-trial 240` | `kconfig/sdkconfig.cpu240` | `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y`: fixed 240 MHz from boot |
| `--cpu-trial 240dfs` | `kconfig/sdkconfig.cpu240-dfs` | the same, plus `CONFIG_PM_ENABLE=y` and a boot call to `esp_pm_configure()` (max 240, min 160 by `CONFIG_DUNEOS_CPU_TRIAL_MIN_MHZ`, no light sleep): ESP-IDF runs 240 MHz while a task is runnable and the minimum when every core idles |

Each builds in `build-<board>.cpu240/` or `.cpu240dfs/` and combines with `--measure`
(`build-<board>.measure-cpu240/`). Neither can be chosen by a profile, a board file or a release.

## What ESP-IDF needs

- 240 MHz is a documented CPU setting of the ESP32-S3 and the ESP32; the Kconfig choice is all the S3 needs.
  The ESP32's choice is `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240` too. The APB clock stays 80 MHz, so the buses
  below do not move.
- Dynamic frequency (`PM_ENABLE`) adds the power-management lock machinery: each driver that needs a stable
  clock (SPI master transfers, RMT, I2S, the WiFi radio, USB) takes an `APB_FREQ_MAX` or `CPU_FREQ_MAX` lock, so
  the clock does not fall while they need it. The frequency changes at a context switch to or from idle; the
  cost of a change is a PLL-free divider switch on the S3 (microseconds), but code that times itself with the
  cycle counter sees the rate change under it.
- With DFS the interrupt-to-top-task latency of a *sleeping* core gains the time to leave the minimum
  frequency; the trial records it (same histograms, kernel `measure-cpu240dfs`). That kernel prints no figure counted
  in CPU cycles (interrupt-off streaks, usable CPU, the instrument's own interrupts, flash stop windows): with the
  clock changing they are not times, and the report tool refuses a report that has them. The latency histograms
  come from the 10 MHz timers' counter, idle from esp_timer.
- Nothing proves a kernel runs at 240 MHz except measuring it: each core of a measurement kernel compares its cycle
  counter with esp_timer over 200 ms and prints `clock ... measured_mhz=... ok=`. `--cpu-trial 240` states 240 as the
  expected frequency (`CONFIG_DUNEOS_MEASURE_EXPECT_MHZ`), the load scripts require `ok=1`, and the report tool
  refuses a run whose file name says `measure-cpu240` but whose kernel expected or measured 160.

## 160 MHz assumptions looked for

| Place | Finding |
|---|---|
| Busy waits (`hal_time.c`, `drv_usb.c`) | `esp_rom_delay_us` is calibrated from the current CPU frequency by the ROM; scales. |
| `hal_logic.c` (logic probe) | Reads `esp_clk_cpu_freq()` and the cycle counter at run time; scales, its sample ceiling rises. |
| LEDC (`hal_pwm.c`), RMT (LED strip), SPI, I2C, I2S, USB | Clocked from APB (80 MHz) or their own source, not the CPU: unchanged. LED strip timing is from the RMT clock; the 1.25 us bit is not affected. |
| Flash (80 MHz DIO) and the T-Embed's octal PSRAM (80 MHz) | Interface clocks, independent of the CPU frequency. The cache is faster in CPU terms at 240 MHz: more CPU cycles per flash or PSRAM access, so a loop that missed the cache gains less than 1.5x. The board run measures the real gain. |
| Brownout | No `BROWNOUT` setting in the repository; ESP-IDF's default detector level applies. 240 MHz draws more peak current; on a battery with the radio transmitting a brownout reset is the thing to watch for in the klog (`brownout` is in the scripts' alert pattern). |
| WiFi | The blob needs 80 MHz or more; 240 is supported. Its throughput on the S3 at 160 MHz is CPU-limited at high rate, so a gain is expected and the run measures it (WiFi send, the figure `kBps`). |
| dbt budgets | `stackusage.py` computes stack bytes from compiler frames, independent of the clock. The only time budgets are board script timeouts (seconds), looser than a 1.5x change. |
| App timing in apps (`ledbench`, bala's 4 ms loop) | Measured in microseconds from the system timer, not from cycles. bala's control loop is time-driven: it gains margin, not speed. |
| Cycle-count figures in docs | Only `sdk/led/README.md` (corrected). |

## What the board run must measure

Per board (CardPuter, T-Embed, M5Core), 160 MHz kernel against `--cpu-trial 240` against `240dfs` (one board),
all with `--measure`, three runs each, roles idle, WiFi send and display:

1. The speed gained by a fixed computation: `usable_mhz` of the `work` line (a probe that is clock-bound), and
   `ledbench math` (ns per pixel) for a real function mix.
2. App loading time: a fixed app launched from the shell (`time` around `run`), cold, three times.
3. A redraw: `gfx_demo` seconds per frame set, and the display role's `usable_mhz` and latency during it.
4. WiFi: `test_netmem` kBps send and receive.
5. Latency: the timer-to-top-task histogram (timed on a clock the CPU frequency does not drive) and the longest
   interrupt-off section (a cycle count: at 240 MHz the same section is shorter in microseconds; the table says
   which kernel). The `clock` line's `measured_mhz` is read first: 240 +/- 1 %.
6. **Current drawn.** Only the T-Embed has a gauge that reports current (the `bqinfo` app reads the BQ27220's
   AverageCurrent; `/sys/class/power_supply/battery/` has status, capacity and voltage but no current in this
   tree). The idle current needs the cable out: `tests/board/measure-current-start.yaml`, a person unplugs for 12
   minutes, `measure-current-read.yaml`. The CardPuter and the Core have no current sensor: their cells are "not
   measured, no sensor", and the claim would need a meter in series.

## Reading the result

Raising the clock is worth it for the scheduler design only if (a) `usable_mhz` rises by close to 1.5x on the
roles that matter, (b) the interrupt-off times in microseconds fall rather than stay (a section bound by flash
or PSRAM does not), and (c) the T-Embed's idle current and the WiFi-send run do not hit a brownout or a
temperature the case cannot take. With DFS the question is the latency of the first interrupt after idle.

## How an app would know how fast it runs

Today it cannot. `/proc` holds `meminfo`, `mounts`, `net/route` and the per-task `status` (`vfs_procfs.c`); there
is no `/proc/cpuinfo`, `<duneos/board.h>` carries no clock, and the API table exports no clock query. A kernel
built with `--cpu-trial 240` therefore shows its frequency nowhere an app can read: `--cpu-trial 240dfs` logs
`dynamic frequency on: 160..240 MHz` once at boot, and the measurement kernel prints `cpu_mhz=` in its
`measure: begin` line (which is for people, not apps).

What a user of 240 MHz would need, if the owner decides to ship it: a read-only `/proc/cpuinfo` (one attrfs node
in `vfs_procfs.c`, the Linux layout `cpu MHz : 240.000`, plus `cpu cores`) filled from the platform's current and
maximum clock, with a permission row (`fs_perm.c`), the ADR 047 table and the host test. With DFS it would show the
current clock, which changes between two reads, and a `cpu max MHz` line. It is a new interface, so it is not built
here: it needs the owner's validation, a spec and the docs in the same change. Until then an app that must adapt
measures itself (a fixed loop timed against `clock_gettime`), which is what `ledbench math` does.
