# Network memory

The network stack is the largest single user of internal RAM on a board without PSRAM, so every network feature has a cost that is written down, measured on a board and checked when an image is built. This page is how to read those costs, how to declare what an image needs, and which knobs trade memory for speed.

## What the network holds

Three kinds of cost, all in internal RAM:

- **Static**: the `.data` and `.bss` and the IRAM that the network's code and tables take at link time, whether or not WiFi ever starts. `dbt ram-ledger static --board <board>` reads the linker map of the last kernel build and prints it per component: the WiFi blob and its supplicant, `esp_wifi`, lwIP, the DHCP server, the event loop, and DuneOS's own driver, registry, socket bridge and soft-AP link.
- **Per mode**: what the stack holds once it is up. A *mode* is `sta` (the station, associated and idle), `ap` (the soft access point, no station), `apsta` (both) or `eth`. A mode lists the internal bytes it holds and the largest free block it leaves.
- **Per unit**: what each open UDP socket, TCP socket, established TCP connection and associated AP station adds, and the extra that traffic in flight can hold.

The largest block matters as much as the total: on a board without PSRAM an app's heap pool is one contiguous allocation, and the network leaves the heap fragmented.

## Reading the ledger

The ledger is created at boot, so it exists from the start, with only the steps that have run so far. Each
step is one bring-up or tear-down: the internal free memory before and after it, the signed change and the
largest block left. The table keeps the 16 most recent steps; the kernel updates it in place, so it costs
the same however long the board stays up. It also counts the socket descriptors held now and the most held
since boot.

The ledger is the binary record `/run/netmem` (`netmem_record_t` in `<duneos/netmem.h>`), and the
kernel also writes each step to the log at debug level, but the table does not depend on it: a build that
silences the log still fills it. `free` prints the memory the kernel reports and nothing more: it reads
`/proc/meminfo` like the procps tool. The ledger is read as text from the same file, `cat /proc/meminfo`,
after the memory keys: one `NetStep:` line per recorded step, oldest first
(`NetStep:   wlan0  associated    free 100000 ->  90000 (-10000) largest  40000`, all in bytes, `-` when the
step has no interface), then `NetSockets: open <n> peak <n>`. A board with no network driver prints neither.
The boot stack of the main task is `BootStackTotal:` and `BootStackPeak:`, in bytes, after the same keys. `MemFreeBytes:` carries the internal free memory in bytes, where `MemFree:` rounds up to kB; on a board with a network driver the `NetStep:` and `NetSockets:` lines follow it.

## What the M5Stack Core holds at idle

A plain ESP32 with no PSRAM boots a stock ESP-IDF image to 279136 B of free internal RAM and a DuneOS
image to 61892 B, 217244 B less, before any WiFi starts. `idle_itemized` in
`boards/m5stack-core/ram_budget.yaml` itemises that gap row by row and `project/net-ram-ledger.md`
renders it next to the reclaim decisions: the kernel's static data, the 64 KiB app arena (the 8 KiB
captured pool is carved inside it), the executable pool (64 KiB before it moved to the IRAM-only region), the klog ring, the `/tmp` files, the task
stacks, FreeRTOS and ESP-IDF statics, the IRAM that displaces DRAM on this chip, and the heap's own
overhead. A calibration build (`flash kernel --build-only --net-tune probe`) also logs one line per heap
region at kernel-ready and once the boot set is up (`heap <label> region <n> start= size= free= largest=
caps=`), which is how the rows are filled; a shipped image carries neither the lines nor the code.

On this board the klog ring is kept in RTC SLOW memory, as on the ESP32-S3: 7680 B there instead of 16 KiB of
DRAM, and it survives a warm reset. WiFi needs about 36 KB of free internal RAM at its first bring-up
(31936 B for the driver and 4016 B for lwIP's start on the CardPuter, 30268 B and 4036 B on the M5). The
driver's free-RAM floor is a figure per board: the CardPuter declares 44144 B and the M5 42496 B (each its
measurement plus an 8 KiB margin), and a board with no measurement of its own keeps 56320 B until one is
made. Below its floor, or below a 16 KiB largest block, the driver refuses to start.

On the M5 with `m5stack-core-default`, the boot set and the launcher leave about 79 KB free with a 46 KiB
largest block. The station starts beside them and holds its link, leaving about 21 KB free and a 16 KiB
largest block once associated with `wpa_supplicant` resident. That is short of the target (96 KiB free at idle,
33792 B with the station associated), and it shows: a sustained TCP send stalls, a game cannot load beside
the station, a soft-AP next to `wpa_supplicant` leaves too little to start another command, and after a stop
that followed a soft-AP the largest block is below 16 KiB, so the radio does not start again until the next
boot. `ap_smoke` alone as a soft-AP leaves about 26 KB, enough to serve a station.

## Where the M5's code lives

On the plain ESP32 the loader's exec pool is the IRAM-only range of internal RAM, the part of the chip's
memory that holds code and cannot hold data: from the end of the kernel's own code (`_iram_end`) up to the
D/IRAM alias. The HAL reserves that range from the heap at boot (`arch/xtensa_esp32/hal/hal_exec_ram.c`), so
the allocator never sees it and takes none of it for its own bookkeeping. The pool is that range less a 512 B
guard, and `CONFIG_DUNEOS_EXEC_POOL_KB` (128 on this chip) caps it. On the M5 Core it is 74320 B. The boot log names both
parts (`exec pool: iram-only <n> B, dram 0 B`), and `/proc/meminfo` reports them (`ExecPoolSize`, `ExecPoolUsed`, `ExecPoolIramSize`, `ExecPoolIramUsed`). The loader writes
code there with aligned 32-bit stores only, so a load needs no copy of the code image in data RAM: the
transient of a launch no longer grows with the app's code. If the range is smaller than 8 KiB plus
the guard, the loader falls back to a D/IRAM pool and logs one warning, so such a board still loads apps.

A load whose code does not fit the IRAM-only part may take an overflow range from the 8-bit heap, never more
than 12544 B on the M5 Core in all. Each range is opened for the load that needs it and sized to that app, served by the same
best-fit placement as the IRAM-only part, and goes back to the heap when the last app in it exits, so the heap
holds nothing for code while no app lives there. A block never straddles two ranges: an app whose single code
image is larger than the IRAM-only part's largest free extent must fit the overflow bound, and the overflow
logs one warning naming the app and its size.

The M5 declares `exec_keep_bytes: 48080` in `board.yaml` (`CONFIG_DUNEOS_EXEC_KEEP_BYTES`). The loader keeps one
whole IRAM-only extent of that size for the biggest app, `bala` (48072 B), and sends an app of 4096 B or more to
an overflow range when placing it in the IRAM-only part would leave its largest extent below the figure; a
smaller app is a command and stays in the pool. On the M5 `uart_shell` (23596 B),
`battery_daemon` (1028 B) and `bala` (48072 B) fit together in 72696 B, so at idle the heap holds nothing for
code, and `wpa_supplicant` (7876 B) is the one resident that runs from the overflow while it lives. `dbt system
size` places the boot set in launch order with the same rule and fails a scenario in which an app finds
neither range.

The gate's overflow row adds the exec margin (4356 B on the M5 Core: the biggest command that loads later, `wpa_migrate`) to what the resident
apps hold, so it reads more than the resident apps keep there at rest; the idle free-RAM target counts
only the resident part.

In a board's `ram_budget.yaml`, `exec_pool` is the IRAM-only capacity, `exec_overflow_max` the 12544 B bound, `exec_keep` the kept extent, and `exec_pool_8bit_released` the 65536 B of 8-bit heap that the former pool took, which `dbt system size` adds back to the free RAM measured before this layout until a run on the new one replaces the figure.

The pool's free-RAM floor and largest-block floor are board figures. `wifi_min_free_internal` and
`wifi_min_largest_block` in `board.yaml` become `DUNEOS_WIFI_MIN_FREE_INTERNAL` and
`DUNEOS_WIFI_MIN_LARGEST_BLOCK`; a board that declares neither keeps 56320 B and 16384 B. These are the WiFi
driver's start thresholds, not the pool's. The M5 also asks for two static receive buffers
(`wifi_static_rx_buffers: 2`, the smallest value bspgen accepts), which frees about 3.3 KB while associated and
is the only measured setting whose sustained TCP send completes.

What WiFi needs on the M5: 30268 B for the driver's first start and 4036 B for lwIP's, plus the 8192 B margin
make the 42496 B floor; with the station associated and `wpa_supplicant` resident the board holds about 21 KB free.
What `bala` needs: its 47212 B of code in one IRAM-only extent (none of the 8-bit heap), and its own heap pool
declared in `apps/user/bala/duneos.yaml`.

The M5's remote for `bala` runs over the station. A soft-AP beside `wpa_supplicant` leaves too little internal RAM
for the remote's connections, and a station is what a phone or the headless peer already has.

## What WiFi returns when it stops

WiFi gives its memory back. When the last process that used the radio exits, or an interface is taken down with `ifconfig wlan0 down` / `ifconfig ap0 down` and nothing else needs the radio, the driver stops and de-initialises it and `wlan0` leaves the stack; the next WiFi call brings it back. The two ledger steps `STA_DETACH` and `DRIVER_DEINIT` show in the ledger as `detach` and `driver deinit`.

Not everything comes back. A **permanent** part stays resident for the life of the boot: lwIP's TCP/IP thread and its stack (lwIP has no stop). The NVS and the default event loop that the WiFi start brings up are freed when the radio stops, and started again by the next WiFi call; a loop that something else created first is left in place. `dbt ram-ledger` prints it in its own table, and the modes table shows what each mode holds, what is returned on teardown (held minus permanent) and the permanent total. The permanent figures live in each board's `ram_budget.yaml` under `permanent:`, with their basis; a figure that is an estimate says so.

A radio on a companion chip (hosted WiFi) cannot be de-initialised: the driver logs once that the radio is kept up and nothing is returned.

Two things keep the radio up on purpose: an open `/dev/raw80211` descriptor, and a kernel task that used WiFi.

## Declaring what an image needs

A profile may declare its network use in `profile.yaml`:

```yaml
network:
  modes: [sta, ap]      # the modes the image can bring up
  tcp_connections: 2    # established connections held at once
  sockets: 4            # open sockets held at once
  ap_stations: 2        # stations associated to the soft-AP at once
```

Every key is optional. Modes are also inferred from what the profile ships: `wpa_supplicant` gives `sta`, an access-point app gives `ap`, and both together give `apsta`. A declaration only adds to the inference, never removes from it. `modes` accepts `sta`, `ap`, `apsta` and `eth`; any other name, any other key, or a negative or non-integer count is refused by name.

`dbt system size --profile <name>` adds a **network** scenario for the combination. It charges the modes' bytes plus the per-unit cost times the counts against what is left of the board's measured boot once the profile's apps are resident, and fails when what remains is below the floor, or when the mode's largest block is below the floor for blocks. A mode whose only figure is an estimate is charged and labelled `(estimate)`. A mode or unit with no figure at all fails as `cost unknown`: a feature does not ship uncosted. A shortfall that is known and tracked is listed under `known_shortfalls` in the board's capacity file, which turns the failure into a warning that names its reason.

## The capacity file

`boards/<board>/ram_budget.yaml` holds the measured capacity of the board. Its `network` section is the ledger:

| Section | Holds |
| --- | --- |
| `static` | for each component, the internal `dram` and `iram` bytes from the map |
| `modes` | for `sta`, `ap`, `apsta`, `eth`: `internal_bytes` held and `internal_largest_after` |
| `per_unit` | `udp_socket`, `tcp_socket`, `tcp_connection`, `ap_station`, `in_flight` |
| `floor` | `internal_free` and `internal_largest` that must remain with the network up; they default to the board's internal margin and to the 16 KiB block the WiFi driver demands |
| `psram` | for each component, whether its dynamic part goes to PSRAM: `yes`, `no` or `unknown` |

Every figure is `{value, source, date, commit}`. `source` is `map` (read from a linker map), `measured` (read from a running board), `computed` (derived from a knob value or another figure) or `estimate`. An estimate names its `basis` instead of a commit. A figure that has not been measured is left out of the file; it is never `null`.

`dbt ram-ledger table` prints the whole ledger as one table. `dbt ram-ledger static --board <board> --check` compares the map with the recorded static figures: it fails when a component grew by more than 256 bytes, when an object of the WiFi blob is linked that no component claims, or when the board has no `network.static` record. A change that grows the network's static cost updates `network.static` in the same change.

## Tuning knobs

The defaults in `sdkconfig.defaults` are frugal: they favour a board without PSRAM over throughput. These are the knobs, and what moving each costs.

| Knob | Lower | Higher |
| --- | --- | --- |
| `ESP_WIFI_STATIC_RX_BUFFER_NUM` | less memory held always | fewer dropped frames under load |
| `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM`, `ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` | a lower in-flight peak | more throughput, a higher peak while traffic flows |
| `ESP_WIFI_CACHE_TX_BUFFER_NUM` | less memory | more frames queued while the link is busy |
| `LWIP_TCP_WND_DEFAULT`, `LWIP_TCP_SND_BUF_DEFAULT` | less memory per connection | more throughput per connection |
| `LWIP_MAX_SOCKETS` | fewer sockets, less memory | more concurrent sockets |
| `LWIP_TCPIP_TASK_STACK_SIZE` | less memory | headroom for the stack's own work |
| `LWIP_DHCPS_MAX_STATION_NUM` | fewer stations on the access point (the radio admits no more than the DHCP server serves) | more stations |
| `ESP_WIFI_AMPDU_RX_ENABLED` | off: the block-ack window buffers stay free | on: much better receive throughput, the biggest single buffer cost |

Chips differ. On the plain ESP32 the IRAM is not heap, so moving code between IRAM and flash trades differently than on the ESP32-S3, whose IRAM is the same SRAM as the heap. Figures never carry from one chip to another.

### Sending on a TCP socket with `select()`

A TCP socket reads writable in `select()` and `poll()` as soon as one byte of its send buffer is free, whatever the buffer size. A sender that writes one small block per wake is woken after each acknowledgement, so blocks of any size from 128 B up run at the link's speed. The consequence is that a non-blocking `send()` may be short: with one byte free it takes one byte. The app keeps the rest and sends it on its next wake, and a loop that writes until `send()` answers `EAGAIN` fills the buffer in one wake. A short send is not an error.

`TCP_NODELAY` is useful for small messages that expect an answer: without it the stack holds a small segment while an earlier one is unacknowledged, and the peer's delayed acknowledgement can add up to 250 ms. A sender that streams needs no such option.

A sender that fills the buffer with small blocks keeps more data in flight than before, and a connection's peak internal RAM while it sends is a little higher; the probe's `source-peak` figure measures it.

### Trying a knob set

A tuning variant is a `.defaults` file in `tests/board/net_tune/`. Build one into its own directory, leaving the default build and its `sdkconfig` untouched:

```
python3 tools/dbt.py flash kernel --build-only --net-tune dyn_rx_4
```

The result is `build-<board>.net-dyn_rx_4/`. `--net-tune probe` builds the calibration variant (`kconfig/sdkconfig.net-ram-probe`): it turns on lwIP's statistics so the per-unit costs can be cross-checked. It is for measuring and is never shipped. A value ESP-IDF refuses does not fail the build: Kconfig drops or clamps it, so read the resulting `sdkconfig` of the variant to see what was applied.

No default has changed yet, so no per-board key exists. The first knob that wins on one board is added as a typed `network_memory:` block of that board's `board.yaml`, translated by bspgen, so it changes that board's build and no other (bspgen refuses a raw `kconfig:` line for the same symbol); a value that is better on every board goes to `sdkconfig.defaults` instead.

## The probe app

`test_netmem` is a side-loaded app (`apps/user/test_netmem`) that exercises the stack and prints one `netmem:` line per step with the internal free, largest and low-water figures and their change from the start of the run:

```
test_netmem sockets tcp 4          # open 4 TCP sockets, then close them
test_netmem sink 5601 60           # accept connections and drain them, for 60 s
test_netmem source 192.168.4.2 5601 30   # send for 30 s, report KB/s
test_netmem source 192.168.4.2 5601 30 1024 one   # 1024 B blocks, one send per writable wake
test_netmem conns 192.168.4.2 5601 2     # hold 2 established connections
```

A daemon started from the shell with `&` is a job of that shell and holds about 1.3 KB of kernel heap
for its output buffers while it lives, on top of the app itself: a measurement that must not count that
starts the daemon with `start-stop-daemon -S -b -x PATH` instead.

It keeps its own buffer in its heap pool, so its own memory stays out of the kernel's figures.

By default the probe waits up to 15 s for a default route before it starts. A peer that is a stand-alone
access point gives none, so `--peer <ipv4>` before the mode makes it wait for an address of the board's own
station interface instead (`test_netmem --peer 192.168.4.1 source 192.168.4.1 5601 30`); a malformed
address ends the run with a usage message. `get <ipv4> <port> <path>` fetches one page over HTTP/1.0 and
prints the status line and the number of body bytes, which is how a station is checked against the board's
own access point (`test_netmem --peer 192.168.4.1 get 192.168.4.1 80 /`); it is a measurement aid, not
an HTTP client.

In the calibration build `/run/lwipstats` lists lwIP's `memp` pools and its `mem` heap. ESP-IDF's
lwIP takes both from the C heap, which turns lwIP's own pool and heap statistics off even when statistics
are on, so that build also defines `MEMP_STATS` and `MEM_STATS` for every component. If a lwIP build keeps no
counters the file says so on its first line instead of reading back blank.

## Adding a network feature

A new network feature states its predicted internal-RAM cost, static and per mode or unit, before it is built; fills or updates the `network` rows of the boards it runs on from a measurement; and keeps `dbt ram-ledger static --check` and `dbt system size` green. The components list is `tools/dbt/net_ram_components.yaml`: a feature with objects of its own adds a component there.
