# App manifest & capabilities

Every DuneOS app carries a `duneos.yaml` manifest. It is the one file that
turns a C source tree into a loadable `.dap`: it names the app, declares what it
is allowed to touch, sizes its stack and heap, and pulls in the SDK libraries it
builds against. `dbt build` reads it, compiles the app, and embeds the manifest
as a JSON string in the ELF so the kernel and the launcher can read it back.

This page is the field reference. For the hands-on build flow see
[Writing an app](../writing-an-app.md); for the symbol table the permissions
gate, see [The ABI](../abi.md).

## Where the manifest lives

The manifest exists in three forms along the toolchain:

```mermaid
flowchart LR
    A["duneos.yaml<br/>(hand-written)"] -->|dbt build| B["compact JSON<br/>.duneos_manifest section"]
    B -->|loader, cJSON| C["duneos_app_manifest_t<br/>(kernel)"]
    B -->|libappmeta, string scan| D["appmeta_t<br/>(launcher)"]
```

- **`duneos.yaml`** — the source of truth you edit, next to the app's `.c`
  files. A legacy `manifest.json` is still accepted but deprecated.
- **`.duneos_manifest`** — `tools/dbt/builder.py` serialises the manifest with
  `json.dumps(…, separators=(",", ":"))` (no whitespace) into a `const char[]`
  tagged `__attribute__((section(".duneos_manifest")))`, so it travels inside
  the `.dap` with no separate file on the SD card. Before embedding, dbt drops
  `optional_capabilities`, injects the resolved `arch`, and overwrites
  `stack_size` with its computed value (see below).
- **`duneos_app_manifest_t`** — `abi.h`'s C struct. The loader parses only the
  fields it needs (`name`, `version`, `arch`, `required_abi_version`,
  `permissions`, `stack_size`, `heap_size`, `wdt_timeout_ms`) with cJSON and
  ignores everything else, per
  [ADR 006](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/006-manifest-extensibility.md).
- **`appmeta_t`** — `sdk/app/libappmeta.c` reads the same section *without
  loading the app*, by a scoped string scan, to populate a launcher's grid.

### What the loader checks at load

Before an app runs, `duneos_loader` validates the manifest (`loader.c`):

| Check | Rule | On failure |
| --- | --- | --- |
| ABI | `required_abi_version <= DUNEOS_ABI_VERSION` (currently **13**) | app rejected |
| Architecture | `arch` matches the running kernel's ISA, when present | app rejected |
| Permissions | each kernel symbol's `required_perm` bits ⊆ `permissions` | app rejected (`-EACCES`) |

The permission check is per *symbol*, before any section is loaded: one
`required_perm` the manifest does not grant refuses the whole image with
`-EACCES` (an import the kernel does not export: `-ENOENT`; a malformed symbol
name: `-EINVAL`), each offender logged. Filesystem and `/dev` access is handled
differently — see [Permissions](#the-permission-bitmask) below.

## Fields

### Identity (required)

| Field | Type | Meaning |
| --- | --- | --- |
| `name` | string (≤ 63 chars) | app name; shown by the launcher and used for init dedup |
| `version` | string (≤ 15 chars) | free-form version, e.g. `"0.1.0"` |
| `required_abi_version` | int | minimum ABI the app needs; the loader rejects it if higher than the kernel's `DUNEOS_ABI_VERSION` |

These three are the only fields `validate_manifest()` insists on; everything
else is optional with a documented default.

### Runtime

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `permissions` | int bitmask | `0` | OR of the `DUNEOS_PERM_*` bits the app is granted — [see below](#the-permission-bitmask) |
| `heap_size` | int (bytes) | `0` | `> 0` gives the app its own heap pool **and its own task** (spawned mode); `0` runs it on the captured pool the shell lends while it is free, else the kernel heap (ADR 059) |
| `heap_size_psram` | int (bytes) | absent | dbt-only: on a board with `psram_size_mb > 0` the build embeds it as `heap_size`, then drops the field; an RP2350 board embeds it up to 208 KB (`board_facts.LARGE_POOL_BYTES`); on any other board `heap_size` stays. A pool above `DUNEOS_POOL_EXTERNAL_MIN` (8,192 B) is placed in PSRAM, and `dbt system size` charges it to PSRAM, not to internal RAM. The launcher uses it for its decoded wallpaper and icon cache |
| `stack_size_psram` | int (bytes) | absent | dbt-only: on a board with `psram_size_mb > 0` it replaces the `stack_size` override (dbt still takes the larger of it and the computed size); on any other board `stack_size` stays. The resident `usb_shell` uses it: a thin line runner needs 6,656 B where the full interpreter of a board without PSRAM needs 11,264 B |
| `stack_size` | int (bytes) | computed | task stack; dbt **auto-sizes** this (ADR 029) and the manifest value is only a floor/override |
| `wdt_timeout_ms` | int (ms) | `0` | per-app software watchdog timeout; `0` disables it. Kick it with `duneos_wdt_reset()` |

!!! note "`stack_size` is computed, not trusted"
    `dbt build` runs a worst-case stack analysis (`stackusage.py`) and writes
    the result into the embedded manifest. If you also set `stack_size`, dbt
    uses `max(computed, manifest)` — so the manifest value is a safety floor for
    code dbt cannot size (recursion, indirect calls), not the final number.
    `usb_shell` sets `stack_size: 11264` for exactly this reason: its interpreter is
    recursive (ADR 059).

`heap_size` decides where your `malloc` is served from: a pool of your own, or (`0`) the
captured pool the shell lends while it is free, else the kernel heap.
That is on the [SDK overview](../the-sdk.md#captured-vs-spawned) and in
[ADR 016](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/016-captured-app-exit.md).

**A declared heap is never optional.** When `heap_size` is at least the
allocator's smallest pool and neither the app arena nor the kernel heap can
give that block at launch, the launch fails: the image is unloaded, the slot
released, one `alloc failed: '<app>' heap pool …` line is logged and the caller
gets `-ENOMEM`. Before, the app ran with its `malloc` on the general heap,
which pointer validation does not accept, so every `read` into such a buffer
was `EFAULT`. Size `heap_size` from your real peak, with headroom; `iconcache`
shows the arithmetic in its manifest.

### Build

| Field | Type | Meaning |
| --- | --- | --- |
| `capabilities` | list of tokens | abstract needs (e.g. `display`, `radio`) the resolver maps to concrete SDK sources + board drivers (ADR 014) |
| `sources` | list of paths | extra `.c` files to compile, with `$SDK/` and `$ROOT/` prefixes |
| `optional_capabilities` | list of tokens | like `capabilities`, but skipped on a board without the hardware instead of failing the build; dbt-only, dropped before embedding |

A `capabilities` token is a build-time contract: an app that lists `display` is
**not built** on a board without a display (`CapabilityMissing`). `sources` is
the escape hatch for files no capability pulls in — note that `launcher` lists
`$SDK/input/libinput.c` and friends explicitly because no single capability owns
them.

The `imu` token needs a `board.yaml` `imu:` block (see
[Adding a board](../adding-a-board.md)). It links `$SDK/sensor/imu.c` and the chip
backend `$SDK/sensor/lib<imu.type>.c`, and puts the bus, address and axis map in
`<duneos/board.h>`. The backend speaks SMBus, so the app also lists
`$SDK/i2c/smbus.c`. The API is on the [IMU page](../../../sdk/sensor/imu.md).

### Launcher & deploy metadata

These travel in the embedded JSON but the **kernel never reads them** — they are
for `dbt` and the launcher (`libappmeta`).

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `category` | token | `"Other"` | launcher screen: one of `radio`, `nfc`, `wifi`, `tools`, `games`, `utilities`, `system`. An unknown token maps to `Other` |
| `icon` | string (≤ 64 chars) | — | the icon's name: with `icon_svg`, the cache file name `<name>.dr` (1 to 31 of `A-Za-z0-9_-`); verbatim otherwise |
| `icon_svg` | string (≤ 2 KB) | — | the app's icon as a restricted SVG, or an `icon.svg` file beside `duneos.yaml` that dbt embeds as this field (both at once is an error). `path`, `circle` and `rect` only, at most 8 shapes, ASCII, a `viewBox`; `fill` is a theme role (`cat`, `fg`, `accent`, `tile`, `border`), never RGB. dbt validates it with the device's parser and renders `/sd/share/icons/<theme>/<size>/<icon>.dr` for every theme and carousel size; `iconcache` renders what is missing on the device ([ADR 023](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/023-app-icon-assets.md)) |
| `launchable` | bool | `true` | `false` marks a boot asset (splash) or the launcher itself so it is not a menu entry |
| `requires` | mapping | `{}` | hardware the app needs — warned about, never hidden ([ADR 045](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/045-manifest-requires.md), [below](#the-requires-marker)) |
| `data` | list of `{src, dst?}` | — | the app's read-only data, installed under `share/<app>/`: in the sysbin as `/share/<app>/` for an app in `apps_flash`, on the SD as `/sd/share/<app>/` for an app in `apps_sd` (or one a profile lists in `data_on_sd`). dbt-only: it is not embedded in the binary. [Rules below](#the-data-field) |
| `opens` | list of extensions | — | file-type associations (e.g. `[".scn"]`); a resolver matches a file to its handler app (ADR 026) |

`validate_manifest()` type-checks `icon`, `icon_svg`, `launchable`, `category` and
`requires`, and prints a non-fatal `WARNING` for any key it does not recognise —
so a typo like `stak_size:` is visible without failing the build.

## The `data` field

`data` lists the files an app reads at run time. Each entry is `{src, dst}`:

- `src` is an app-relative path, `$SDK/…` or `$ROOT/…` (resolved and bounded like `sources`).
  It is a file, a directory (its files, recursively, keeping their relative paths) or a glob.
  A `src` that matches nothing is an error.
- `dst` is optional: a relative sub-directory under `share/<app>/` (default: the root of that
  directory).

dbt installs the files under `share/<app>/`, where `<app>` is the manifest `name`. The profile
decides the place: the sysbin image for an app in `apps_flash`, the SD card for an app in `apps_sd`
or for a flash app the profile lists in `data_on_sd`. The app finds a file with
`duneos_share_path()`: the SD copy first, then flash ([Shipping data with your
app](../writing-an-app.md#shipping-data-with-your-app)).

These are refused, and the error says what `dst` means now: an absolute `dst`, a `dst` starting
with `sd/` or containing `..`, a `dst` equal to the app's own name, two entries that produce the
same file, and a `src` that matches nothing. The names `icons`, `wallpapers` and `themes.bin` are
used directly under `share/` by the system, so an app cannot be named after one.

## The permission bitmask

`permissions` is the OR of the `DUNEOS_PERM_*` bits from
`kernel/duneos_kernel/include/duneos/abi.h`:

| Bit | Value | Constant | Grants access to | Kernel `CONFIG_DUNEOS_DRV_*` |
| --- | --- | --- | --- | --- |
| 0 | 1 | `GPIO` | `/dev/gpiochip0` | `GPIO` |
| 1 | 2 | `UART` | `/dev/uart*` | `UART` |
| 2 | 4 | `SPI` | `/dev/spidev*` | `SPI` |
| 3 | 8 | `I2C` | `/dev/i2c-*` | `I2C` |
| 4 | 16 | `NET` | sockets / WiFi | `WIFI` |
| 5 | 32 | `FS_READ` | `open`/`stat`/`opendir` | — (VFS core) |
| 6 | 64 | `FS_WRITE` | mutating FS calls | — (VFS core) |
| 7 | 128 | `BATTERY` | battery read | — (ADC driver *or* userspace daemon) |
| 8 | 256 | `INPUT` | `/dev/input/event*` | `INPUT` |
| 9 | 512 | `FB` | `/dev/fb0` | `FB` |
| 10 | 1024 | `NET_RAW` | `/dev/raw80211` (frame injection) | `RAW80211` |
| 11 | 2048 | `AUDIO` | `/dev/dsp` PCM (ADR 049) | `I2S` |
| 12 | 4096 | `TIME` | `settimeofday` (ADR 053) | — (kernel core) |
| 13 | 8192 | `FIRMWARE` | `/dev/companion*` (companion chip firmware) | `COMPANION` |
| 14 | 16384 | `NET_ADMIN` | changing an interface address, a route or a DHCP server (the `SIOC*` writes), checked at call time | `WIFI` |
| 15 | 32768 | `POWER` | `/dev/power`: wake locks and deep sleep | — (kernel core) |

So `permissions: 869` is `GPIO | SPI | FS_READ | FS_WRITE | INPUT | FB`
(1+4+32+64+256+512) — the typical graphical app. `permissions: 112` is
`NET | FS_READ | FS_WRITE` (a network daemon).

### Two enforcement points

A permission bit is checked in one of two places, never both:

- **Load time, per symbol.** Each entry in the kernel symbol table carries a
  `required_perm` (`duneos_symbol_t`). If the manifest lacks those bits, the
  loader refuses to resolve that symbol. This covers device-specific calls.
- **Call time, by the VFS.** `open` is one symbol the app defines itself, so a
  per-symbol check cannot tell a read from a write. The kernel therefore checks
  `FS_READ` on `open`/`stat`/`opendir`, `FS_WRITE` on every mutating call
  (`unlink`/`rename`/`mkdir`/`rmdir`/write-open), and the matching device bit on
  `open` of the `/dev` node, at call time
  ([ADR 046](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/046-fs-write-at-call-time.md),
  [ADR 047](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/047-fs-read-and-device-bits-at-call-time.md)).

!!! warning "A bin app that reads its arguments needs `FS_READ`"
    Shell built-ins fetch `argc`/`argv` with `duneos_bin_args()`, which
    `open()`s `/tmp/.exec_args` — gated on `FS_READ`. With `permissions: 0` that
    open fails silently, `argc` comes back `0`, and the app never sees its
    arguments. Any arg-reading bin must declare at least `permissions: 32`.

### `dbt system check`: permissions vs the board

A permission is only half the story — the bit grants the app access, but the
kernel built for the board must actually have the driver compiled in, or the
`open` succeeds against nothing. `tools/dbt/capability_map.py` bridges the two:

- `PERM_NAMES` maps each bit value to its constant name (for messages).
- `PERM_TO_CONFIG` maps each bit to the `CONFIG_DUNEOS_DRV_*` that must be `=y`
  for it to work. `FS_READ`/`FS_WRITE` map to `[]` (VFS core, always built);
  `BATTERY` maps to `[]` too, because its driver may be a userspace daemon.
- `decode_perms(mask)` lists a mask's permissions in human form.
- `check_app(name, mask, sdkconfig_lines)` returns the errors where a declared
  permission has no matching `=y` in the board's `sdkconfig.board`.

`dbt system check` runs `check_app` for every app in a profile against the
active board's kernel config and aborts **before** compiling if an app wants a
driver the board does not build. Keep `PERM_TO_CONFIG` in sync with the
`DUNEOS_PERM_*` bits in `abi.h`.

## The launcher view: `appmeta` & categories

`sdk/app/libappmeta.c` (`<duneos/appmeta.h>`) reads the embedded manifest from a
`.dap` *without loading it* — no relocation, no exec pool — through the shared
`lib/elf` reader (ADR 043). It fills an `appmeta_t`:

```c
typedef struct {
    char     name[32];      /* manifest "name"                     */
    char     icon[64];      /* manifest "icon", or ""              */
    bool     has_display;   /* capabilities[] contains "display"   */
    bool     launchable;    /* "launchable" (default true)         */
    bool     req_psram;     /* requires.psram                      */
    uint32_t req_min_heap;  /* requires.min_heap, bytes            */
    bool     req_keyboard;  /* requires.keyboard                   */
    uint8_t  category;      /* appmeta_category_t (default OTHER)   */
} appmeta_t;
```

The launcher uses it to show the manifest `name` instead of a bare filename,
keep its grid to graphical apps (`has_display`), hide boot assets
(`!launchable`), file apps under their `category`, and warn before launching an
app the board does not satisfy.

Categories are an enum (`appmeta_category_t`) whose tokens match
`manifest.py`'s `_CATEGORIES`. `APPMETA_CAT_OTHER` is `0`, so a zeroed struct —
an absent *or* unknown `category` — already defaults to "Other"; a newer token
never breaks an older launcher.

## The `requires:` marker

`requires` ([ADR 045](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/045-manifest-requires.md))
declares board facts an app needs but the build cannot see — PSRAM, a radio
chip, a keyboard. Its rule is **warn, never hide**: a board that does not meet a
requirement still gets the app, and the user is told.

```yaml
requires:
  psram: true        # met when board.info psram > 0
  min_heap: 65536    # bytes of free 8-bit heap the board reported at boot
  keyboard: true     # met when the board's input topology has a keyboard
  radio: cc1101      # a capability token with a driver value
```

| Key | Type | Default | Checked by |
| --- | --- | --- | --- |
| `psram` | bool | `false` | `dbt` (board.yaml `psram_size_mb`) and the launcher (`/board.info` `psram:`) |
| `min_heap` | 32-bit int, bytes | `0` | the launcher only (no static board fact exists) |
| `keyboard` | bool | `false` | `dbt` (input topology) and the launcher (`ioctl(INPUT_GET_TOPOLOGY)`) |
| `<token>` | `true`/`false`/driver string | not required | `dbt` only, against board.yaml capability keys |

### How the verdict is computed

`libappmeta` turns a board's facts into a bitmask:

- `appmeta_requires_check(m, board_info)` reads `/board.info` text and returns
  `APPMETA_UNMET_PSRAM`, `APPMETA_UNMET_HEAP`, or `APPMETA_FACT_UNKNOWN`.
- `appmeta_keyboard_check(m, topo)` uses the live `ioctl(INPUT_GET_TOPOLOGY)`
  answer and returns `APPMETA_UNMET_KEYBOARD` or `APPMETA_FACT_UNKNOWN`.

The crucial distinction is **unmet vs unknown**. A requirement the board
*reports as absent* is `APPMETA_UNMET_*` → the launcher asks "run anyway?". A
fact the board *does not report at all* (an older kernel, a `version == 0`
topology) is `APPMETA_FACT_UNKNOWN` → the launcher logs it and warns on nothing,
because it cannot claim an incompatibility it cannot see.

On the `dbt` side, `requires.py`'s `warn_unmet()` prints one `⚠` line per unmet
requirement at `dbt deploy`, `dbt system flash` staging and `dbt system check` —
and never changes an exit code. A `requires` *token* (`radio: cc1101`) is for
apps that **compile** everywhere but only **work** where the hardware is; an app
that cannot compile without the hardware belongs in `capabilities`, not
`requires`.

## A full annotated manifest

```yaml
name: snake                 # required — shown in the launcher
version: "0.1.0"            # required
required_abi_version: 1     # required — rejected if > kernel DUNEOS_ABI_VERSION (6)

icon: snake                 # launcher icon name; the SVG is icon.svg beside this file
category: games             # launcher screen; unknown → "Other"

# GPIO | SPI | FS_READ | FS_WRITE | INPUT | FB = 1+4+32+64+256+512
permissions: 869

# heap_size > 0 → spawned mode: own task + own heap pool. Lifts the captured
# contract (threads allowed, pool reclaimed on exit).
heap_size: 8192

# stack_size: 4096          # optional floor; dbt auto-sizes and takes the max

requires:                   # ADR 045 — warned about, never hidden
  keyboard: true            # board without a keyboard → launcher marks it

capabilities:               # abstract needs → SDK sources + board drivers
  - display

sources:                    # extra .c files ($SDK / $ROOT prefixes)
  - $SDK/input/libinput.c
  - $SDK/input/libinput_fd.c
  - $SDK/display/gfx.c
  - $SDK/ui/ui.c
  - $SDK/game/libgame.c

data:                       # deploy-time: copy app files onto the SD card
  - { src: levels, dst: snake }

opens: [".snk"]             # ADR 026 — file-type association
```

## See also

- [The SDK](../the-sdk.md) — `libdune.a`, the POSIX layer, captured vs spawned.
- [The ABI](../abi.md) — the symbol table and `required_perm`, the typed
  dispatch table, versioning.
- [Writing an app](../writing-an-app.md) — the build and deploy walkthrough.
- [Kernel / userspace boundary](../kernel-userspace-boundary.md) — the full
  permission rationale.
