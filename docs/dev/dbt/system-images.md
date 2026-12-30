# System images and profiles

A **system image** is the LittleFS blob that DuneOS flashes into the board's
`sysbin` partition. It holds the apps that ship with the device plus the boot
recipe, and it mounts at the **root** (`/`), not under `/flash` — so its
contents are `/bin/*.dap`, `/init.yaml`, `/share/icons/`, `/etc/` and so on,
with no prefix. See
[Architecture](../architecture.md#flash-first-vfs-mounting-at-the-root) for the
mount order; this page is about how the image is composed, validated and
flashed.

The image is never assembled by hand. It is described by a **profile** — a
declarative recipe under `profiles/<name>/profile.yaml` — and built by the
`dbt system` family of verbs. One profile picks one board, lists the apps that
go into flash versus the ones copied to the SD card, and spells out the two
`init.yaml` files. Flipping between "daily driver", "full build" and
"recovery console" on the same board is a matter of switching profiles, not
editing anything generated.

## What ends up in the image

`dbt system flash` stages a directory tree and packs it into a LittleFS image
sized to the board's `sysbin` partition:

| Path in the image | Source | Notes |
| --- | --- | --- |
| `/bin/<app>.dap` | each app in `apps_flash`, built ELF | the launchable/daemon payload |
| `/init.yaml` | rendered from `init_flash` | boot services (see below) |
| `/init.yaml.safe` | always staged | safe-mode recovery, used only when the board's recovery pin is held |
| `/share/icons/dune/<size>/application.dr` | `assets/icons/application.svg`, rendered at each carousel size of the board | the only image flash keeps: the generic app icon in the default theme (ADR 023) |
| `/share/themes.bin` | `sdk/ui/include/duneos/ui_themes_table.h`, one fixed-size record per theme behind a version header | staged on every image of a board that declares a display; each app reads only the active theme's record, and without the file apps fall back to the navy palette |
| `/etc/…` | `boards/<board>/etc/` text files, copied verbatim | per-board runtime config; images (PNG, `.dr`) are **not** staged, they go to the SD |
| `/share/<app>/…` | the `data:` of each app in `apps_flash` that the profile does not list in `data_on_sd` | the app's read-only data, found by `duneos_share_path()` after the SD copy; counted in the size gate |

Flash is boot-critical only: the image holds no per-app icon and no splash logo.
Those are written to the SD card by `dbt system deploy` (next section), and the
launcher and splash fall back without them — initials or `application.dr` for an
app icon, the procedural mark for the logo — so a card-less boot still works.

## What `dbt system deploy` writes to the SD

| Path on the SD | Source | Notes |
| --- | --- | --- |
| `/sd/apps/<app>.dap` (or `/sd/bin/`) | each app in `apps_sd` | no icon file travels with it |
| `/sd/share/icons/<theme>/<size>/<name>.dr` | every theme x displayed size x (category icons, `application`, the manifest `icon:` of each `apps_flash` and `apps_sd` app, from its `icon_svg`) | rendered on the PC by the device's own renderer (`tools/iconproto`), looked up before flash; `iconcache` on the device renders what is missing |
| `/sd/share/icons/<theme>/icons.pack` | the same images of one theme, every displayed size, in one file | written beside the per-file images by `dbt system deploy` and `dbt release`; the launcher opens it once per redraw (format: `sdk/image/include/duneos/icon_pack.h`) |
| `/sd/share/<app>/…` | the `data:` of each app in `apps_sd`, and of each flash app in `data_on_sd` | an SD file hides the flash file of the same name; `dbt system deploy` removes the files it recorded for an app that the new deploy no longer ships, and the ones of an app whose data the profile now puts in the sysbin |
| `/sd/etc/<same relative path as boards/<board>/etc/>` | the board's `etc/` images, PNGs converted to a panel-sized `.dr` | e.g. `/sd/etc/splash/logo.dr`, which `etc/splash/config.yaml` names |
| `/sd/init.yaml` | `init_sd` | always rewritten |

After a deploy that sent everything, a program in `/sd/bin` or `/sd/apps` that an earlier deploy
recorded in the card's deploy manifest and the profile no longer puts on the card is removed, with
one line each, so a renamed command stops answering under its old name. A file the manifest does
not record is never touched nor listed.

The assets are written even when `apps_sd` is empty. The launcher resolves an icon
of the slot's exact size in this order: the theme's `icons.pack`,
`/sd/share/icons/<theme>/<size>/<icon>.dr`, the same path in flash, then the `application` icon the same way, then a
placeholder; a miss starts `iconcache`. The launcher lists the apps of `/bin`,
`/sd/bin` and `/sd/apps` together, one per display name, the flash copy winning.

The icons, the themes and the wallpapers are shared data under `share/` too, looked up SD first and
then flash like an app's own files, but they are rendered per board, theme and size rather than
copied, so they keep their own pipelines and the names `icons`, `wallpapers` and `themes.bin` are
reserved: no app can be named after one.

`/init.yaml.safe` boots only `usb_shell` so the device always returns to a CDC
console no matter how broken the regular `init.yaml` is. The kernel consults it
at boot **only** when the board's `recovery_pin` is held;
otherwise it follows the normal `/init.yaml` → `/sd/init.yaml` chain.

## The profile schema

`profiles/<name>/profile.yaml` is validated by `dbt system check`. Two keys are
required; the rest default to empty:

```yaml
name: cardputer-default            # must match the directory name
board: m5stack-cardputer           # boards/<this>/ must exist
description: "CardPuter daily driver — USB shell, keyboard, utilities"

apps_flash:                        # apps staged into the sysbin image → /bin
- usb_shell
- kb_iomatrix
- splash

init_flash:                        # rendered to /init.yaml
- { path: /bin/kb_iomatrix.dap, restart: always }
- { path: /bin/usb_shell.dap,   restart: always }
- { path: /bin/splash.dap,      restart: 'no' }

apps_sd:                           # apps deployed to the SD card
- g_shell
- gfx_demo

init_sd:                           # rendered to /sd/init.yaml (often empty)
- { path: /sd/apps/g_shell.dap, restart: always, after: splash }

data_on_sd:                        # optional: flash apps whose data goes to /sd/share/<app>/
- i2cscope
```

| Key | Type | Meaning |
| --- | --- | --- |
| `name` | string | Informational; the **directory name wins** if they disagree (a warning is printed). |
| `board` | string | Target board; `boards/<board>/` must exist. `dbt system use` syncs `.duneos_board` to it. |
| `description` | string | One-line summary shown by `dbt system list`. |
| `apps_flash` | list of names and [group references](#app-groups) | Apps staged into `/bin` inside the image. |
| `init_flash` | list of entries | Boot services for `/init.yaml`. |
| `apps_sd` | list of names and [group references](#app-groups) | Apps copied to the SD card by `dbt system deploy`. |
| `init_sd` | list of entries | Boot services for `/sd/init.yaml`. |
| `data_on_sd` | list of names | Optional. Apps of `apps_flash` whose `data:` goes to `/sd/share/<app>/` instead of the image, for data the app can run without. `dbt system check` refuses a name that is not in `apps_flash`, and the key on a board with `has_sd: false`. |

An **init entry** is a mapping:

| Field | Values | Meaning |
| --- | --- | --- |
| `path` | `/bin/<app>.dap` or `/sd/apps/<app>.dap` | the service to launch. Must match an app in the corresponding `apps_*` list, or `check` fails. |
| `restart` | `always` or `no` | relaunch policy. Note `no` is a YAML boolean — quote it as `'no'`. |
| `after` | app name | optional ordering: hold this service until the named one has started (propagated to the kernel observer). |

App names are the manifest `name` of an app under `apps/system/` or
`apps/user/` — not a path. A repeated name is treated as a typo (staged once,
with a warning), not two payloads.

### App groups

A group names a set of apps once so every profile that wants them lists the group instead of
each app, and a new member reaches every such profile with the group. A group is one file,
`profiles/groups/<name>.yaml`:

```yaml
name: base                         # must match the file name
description: "Files, text, processes, disks and system"
members:                           # app names, in the order they are spliced in; on every board
  - ls
  - cat
when:                              # optional: app -> the capabilities it needs, as in its manifest
  edit: [display, input_events]
excluded:                          # optional: what no board should get by default, and why
  somebin: a reason that is not a board capability
```

A profile names a group with a mapping item in `apps_flash` or `apps_sd`; the item sits where the
members land, so author order is kept and the list it is in decides the placement:

```yaml
apps_flash:
- usb_shell
- { group: base, exclude: [edit] }   # every command but edit
```

Name the group; never name one of its members beside it. A `when:` command is there only on a
board that has its capabilities, so the same line fits a PSRAM board and a plain one. An
`exclude:` carries its reason in a comment. A group in `apps_sd` beside the one in `apps_flash`
takes exactly what the flash entry leaves out. The `*-recovery` profiles stay minimal on purpose, name their few commands and say
so in a comment.

- **Expansion.** Every `dbt system` verb (`check`, `build`, `flash`, `deploy`, `size`, `diff`),
  `dbt release`, the RAM budget, the CI matrix and the profile editor read the expanded lists.
  An app named both explicitly and by the group is staged once, with no duplicate warning.
- **Exclusions.** `exclude:` removes a `members:` or `when:` command for that profile. Naming
  something the group does not place is refused.
- **No nesting.** A group member that is itself a group reference is refused.
- **Capabilities.** A `when:` command whose capabilities the board lacks was never promised:
  it is left out and nothing is printed. A `members:` command the board cannot run is an error
  of `check`, naming the group, the command and the missing capability; so is an app listed by
  name.
- **Both lists.** An app that ends up in `apps_flash` and `apps_sd` after expansion is staged in
  flash only; `check` prints a line for it.
- **Errors** name the profile, the group and the member: an unknown group, a member with no
  manifest, an exclusion of a non-member, a nested reference, and an `init_flash` service that
  names a member the profile excludes.
- **Fit.** A group is never trimmed to fit. When the sysbin overflows, `dbt system size` and
  `dbt system flash` refuse the image and print the group with its member count and block count;
  the fixes are `exclude:`, moving the group to `apps_sd`, or a larger sysbin.
- **The editor** (`dbt tui`, profile editor) shows each member tagged with its group, does not
  let it be unstaged, and saves the reference and its `exclude:` unchanged.

Three groups hold the shell's command-line bins: `base` (files, text, processes, disks and
system), `network` (for a board with a network) and `diagnostics` (pins, buses, input events,
screen capture). A profile that starts a shell names `base` and `diagnostics`, and `network` when
its board has the `net` capability. A test fails when a directory of `apps/system/bin` is in no
group or in two, when a `when:` differs from the manifest's `capabilities`, when a tracked
profile names a group member by hand or starts a shell without naming the groups.

A `when:` entry repeats what the command's manifest `capabilities` declares:

| Command | Needs | The board must have |
| --- | --- | --- |
| `sh` | `psram` | `psram_size_mb` above 0 (the shell hands a `for` or a pipe to it) |
| `edit` | `display`, `input_events` | a display driver and a keyboard matrix, buttons or an encoder |
| `companion` | `companion` | a `companions` entry |
| `usbmode` | `usb_cdc` | `usb.cdc.enabled` |
| `power` | `wake_pin` | `power.wake_pin` |
| `evtest` | `input_events` | a keyboard matrix, buttons or an encoder |
| `iw`, `wpa_cli` | `wifi` | `wifi:` |
| `ping` | `net` | a WiFi radio or a `network:` list |
| `i2cget`, `i2cset`, `i2ctransfer`, `i2c_watch`, `i2cdetect` | `i2c` | an `i2c:` bus |
| `shot` | `screen` | a `display:` section |
| `umount`, `mkfs.vfat` | `sd_card` | `has_sd` not false |

Every other member (the file, text, process and service tools, `gpioinfo`, `gpioget`, `gpioset`, `ifconfig`, `route`,
`mount`) runs on any board.

### The shell finds its interpreter

On a board with PSRAM the resident shell hands every line that needs more than a simple
command to `/bin/sh`. `dbt system check` refuses a profile that starts a shell
(`usb_shell`, `uart_shell`, `jtag_shell`, `telnetd`) on such a board without `sh` in
`apps_flash`; the group carries it.

### The recovery-path rule

A board whose USB is owned by TinyUSB (`usb.mode: otg`, or the legacy `device`)
cannot be reset into ROM download mode by `esptool`. The primary route is
`reboot download` typed in the CDC shell; `dbt reboot --download` (and the
pre-step of `dbt flash kernel` / `dbt system flash`) sends that command itself
and, when the shell is blocked, falls back to the 1200-baud touch
([build and flash](../build-and-flash.md#native-usb-recovery-touch)). The touch
needs the TinyUSB task alive, so the rule is kept. The profile must therefore:

- start `/bin/usb_shell.dap` in `init_flash` with `restart: always`, and
- list `reboot` in `apps_flash` (it is a `/bin` app, not a shell builtin, so an
  SD card cannot be assumed).

A TinyUSB board with no `usb.cdc` is refused outright: no shell can run there.
USB-Serial-JTAG boards (`console: usb_jtag`), UART-console boards and boards
without USB pass, because the hardware gives them a reset into download mode.

The rule is `system.recovery_path_error()`. `dbt system check`, `dbt release`,
`dbt system build` and `dbt system flash` all call it, the last two before
compiling or flashing anything. `dbt system build --board <name>` builds the
union of a board's profiles, which is not a flashable image, so it is exempt.
The failure is one line naming the profile and the board. Staging an image with
`no_init` on such a board only warns.

### Process commands

A profile whose `apps_flash` holds a system shell (`usb_shell`, `uart_shell`,
`jtag_shell` or `telnetd`) must also list `ps`, `kill` and
`service`. `system.process_tools_error()`
names the profile and each missing command, and `dbt system check` fails on it.
`system build` and `system flash` do not enforce it: a missing `ps` costs
convenience, not recoverability. Profiles with no shell (the devkit ones) are
exempt.

## The active profile

Like `.duneos_board`, the active profile lives in a gitignored one-line file at
the repo root:

| File | Purpose |
| --- | --- |
| `.duneos_profile` | the active profile name |

`dbt system use <name>` writes it, and — because the rest of `dbt` keys off
`.duneos_board` — also updates `.duneos_board` to the profile's board. Any verb
that takes `--profile <name>` overrides the active one for that single command.

## The `dbt system` workflow

```bash
python tools/dbt.py system list              # every profile under profiles/
python tools/dbt.py system use <name>        # set .duneos_profile (+ .duneos_board)
python tools/dbt.py system check             # validate the profile against the board
python tools/dbt.py system build             # compile every app the profile lists
python tools/dbt.py system flash             # build, pack the image, flash sysbin
python tools/dbt.py system deploy [sd_path]  # copy apps_sd + write /sd/init.yaml; no path: --mtp or auto-detect
python tools/dbt.py system size              # projected sizes vs partition limits
python tools/dbt.py system diff <other>      # compare the active profile to another
```

| Verb | What it does |
| --- | --- |
| `list` | Lists every `profiles/*/profile.yaml`, marking the active one with `*` and showing each profile's board and description. |
| `use` | Validates the profile exists, writes `.duneos_profile`, and aligns `.duneos_board`. |
| `check` | Validates the profile against the board and the apps' declared permissions (see below). Exits non-zero on hard errors. |
| `build` | Compiles every app in `apps_flash` + `apps_sd` for the profile's board. Refuses to run if `.duneos_board` does not match the profile — run `use` first. |
| `flash` | Rebuilds the profile's apps (unless `--no-build`), stages the tree, packs the LittleFS image, warns if the on-device kernel is stale, and writes it to the `sysbin` partition with `esptool`. |
| `deploy [sd_path]` | Copies `apps_sd` onto the SD card (a directory, `--to <path>`, the board over MTP with `--mtp [bus:devnum or serial]`, or a board with no USB file transfer over its serial shell with `--serial [port]` and `--baud` (`rb` at 460800 by default); with none of them it auto-detects, see [deploying](../../user/deploying.md)), writes the images flash leaves out (app icons, board `etc/` art) under `/sd/share/icons` and `/sd/etc`, then **always** rewrites `/sd/init.yaml` from `init_sd` (even when empty — otherwise a previous profile's services would relaunch at every boot). A file whose size and SHA-256 match the `.dbt-deploy.json` kept on the card is skipped unless `--force`; the command prints `N sent, N skipped, N failed` and exits non-zero on any failure (`tools/dbt/sdtarget.py`). |
| `size` | Prints the kernel size, the **block-accurate** `sysbin` usage and the SD size. Exits non-zero when the image overflows; warns when it leaves less than the free-space margin. |
| `diff <other>` | Shows which apps and init entries differ between the active profile and another — useful before switching builds. |

### How `check` validates permissions

`check` is the cheap gate that runs before any compile. It reports two classes
of problem:

- **Hard errors** (block the build): an app named in the profile has no
  manifest under `apps/`; an `init_flash` entry references an app that is not in
  `apps_flash` (same for `init_sd` / `apps_sd`); a manifest fails validation.
- **Soft warnings** (diagnostic only): an app declares a permission whose kernel
  driver is not compiled in for this board.

The permission check is the bridge in `tools/dbt/capability_map.py`. Each app
declares a `permissions:` bitmask of `DUNEOS_PERM_*` bits in its `duneos.yaml`;
each bit maps to the `CONFIG_DUNEOS_DRV_*` that must be `=y` in the board's
`sdkconfig.board` for that permission to actually reach hardware:

| Permission | Required kernel CONFIG |
| --- | --- |
| `DUNEOS_PERM_GPIO` | `CONFIG_DUNEOS_DRV_GPIO` |
| `DUNEOS_PERM_UART` | `CONFIG_DUNEOS_DRV_UART` |
| `DUNEOS_PERM_SPI` | `CONFIG_DUNEOS_DRV_SPI` |
| `DUNEOS_PERM_I2C` | `CONFIG_DUNEOS_DRV_I2C` |
| `DUNEOS_PERM_NET` | `CONFIG_DUNEOS_NET` (a WiFi or an Ethernet driver) |
| `DUNEOS_PERM_INPUT` | `CONFIG_DUNEOS_DRV_INPUT` |
| `DUNEOS_PERM_FB` | `CONFIG_DUNEOS_DRV_FB` |
| `DUNEOS_PERM_NET_ADMIN` | `CONFIG_DUNEOS_NET` (a WiFi or an Ethernet driver) |
| `DUNEOS_PERM_NET_RAW` | `CONFIG_DUNEOS_DRV_RAW80211` |
| `DUNEOS_PERM_FS_READ` / `FS_WRITE` | none — served by VFS core, always present |
| `DUNEOS_PERM_BATTERY` | none — ADC driver *or* a userspace daemon |

A mismatch is a warning, not an error: most apps over-grant (`permissions: 255`
is a common "all bits" pattern) and the kernel simply declines the unauthorised
symbol lookups at load time. It is still worth reading — a frame-buffer app on a
board with no display will run, but find nothing at `/dev/fb0`.

### Partition fit and the staleness warning

`flash` sizes the image to the board's `sysbin` partition, read from
`boards/<board>/partitions.csv`. Two things can go wrong, both reported with the
offending numbers:

- the staged bytes exceed the partition; or
- the raw bytes fit but LittleFS block rounding and metadata push it over.

`dbt system size` does not estimate that: it stages the exact tree `flash` would, the apps' `data:`
included (`flashimg._stage`), and packs it into a LittleFS of the same geometry (4096-byte
blocks, `_create_image`'s), then reports `used/total blocks`. It fails — exit
code 1 — on overflow only. Fewer than `SYSBIN_MARGIN_PERCENT` (10 %,
`tools/dbt/system.py`) of the blocks free is a warning: the next app may not fit. On overflow `size`
and `flash` print the size the image needs, the flash left and the `sysbin_size_kb` to set,
before any port is opened. An app of the profile that is not built is a failure (it
would silently shrink the measured image): build the profile first
(`dbt system build`). CI's `profile-pack` job runs one job per kernel board: it
builds the union of that board's profiles' apps once (`dbt system build --board
<board>`), then runs `system size` for each of the board's profiles, failing the
job if any does.

The first answer to a profile that no longer fits is to move apps to `apps_sd`, or an
app's data to the card with `data_on_sd`. A board that really needs more sets
`sysbin_size_kb` in its `board.yaml` (a multiple of 4, at least 1024, default 1024), re-runs
bspgen and flashes the new partition table once (the kernel first, then the system image); the
user data partition shrinks, keeps at least 1 MiB, and its content is lost, so save it first. `dbt system size` lists the biggest apps and, below them, each app's data and where
it goes.

### What stays in `apps_flash`

Flash holds the board's shell, `splash`, `launcher`, the input / battery / log /
wifi daemons, `settings`, the `wifi` app, `bqinfo`/`bqprov` on boards with the
BQ27220, and `apps/system/bin/*` (`reboot` and `usbmode` included). Everything
else belongs in `apps_sd`; `tools/dbt/tests/test_assets_sd.py` enforces it for
`cardputer-default`, `cardputer-full`, `cardputer-net`, `t-embed-default` and
`t-embed-gfx`; the same file requires `usbmode` in every non-recovery profile
that has a shell, except `kincony-a16-default`: the Kincony A16 is a plain ESP32
(`cpu: esp32`, UART console, no `usb:` section), with no USB-Serial/JTAG
peripheral for `usbmode` to switch.

Separately, `flash` writes **only** the image — never the kernel. A tree whose
kernel has moved on can be flashed over and over with no sign that half the fix
is missing. So before writing, `flash` reads the `esp_app_desc` version of the
kernel on the device and compares it to the board's `build-<board>/duneos.bin`; if they differ it
prints a warning (not a refusal) telling you to run `dbt flash kernel` too.

### What "full" means

A profile named `*-full` (`cardputer-full`, `t-embed-full`) ships **every app of
the repo that runs on its board**: flash holds the boot-critical set above, the
SD (`apps_sd`) holds the rest. "Runs on its board" is dbt's own verdict: no
capability the board lacks (`capabilities.unavailable`, the check `dbt system
check` refuses on) and no unmet `requires:` (`requires.unmet`: keyboard, PSRAM,
a driver). `tools/dbt/tests/test_full_profiles_ship_every_app.py` fails, naming
the missing apps, when a new app is added and a full profile does not ship it.

Left out on purpose, each with its reason in that test: the test and QEMU
fixtures (`test_*`, `qemu_*`), the alternative console shells (`uart_shell`,
`telnetd`, `jtag_shell`: full boots `usb_shell`), `kb_iomatrix` on a board
with no keyboard matrix. `t-embed-gfx`
stays the narrow portability probe; `t-embed-full` is its superset.

### Recovery images are profiles too

There is no special "recovery mode" command. A recovery image is just a profile
with a minimal `apps_flash` — typically `usb_shell` and `reboot`:

```yaml
name: cardputer-recovery
board: m5stack-cardputer
description: "CardPuter recovery — usb_shell and reboot only, no daemons"
apps_flash:
  - usb_shell
  - reboot
init_flash:
  - { path: /bin/usb_shell.dap, restart: always }
apps_sd: []
init_sd: []
```

Flash it permanently with `dbt system flash --profile cardputer-recovery` when a
series of crashing daemons has made the normal image unusable. This is distinct
from the hold-key path (`/init.yaml.safe`, staged into every image), which is a
one-boot escape hatch rather than a permanent fallback.

### Release images are profiles too

`cardputer-release` and `t-embed-release` are the profiles `dbt release` turns
into the downloadable images. They are **flash-minimal**: `apps_flash` holds the
board's shell, splash, launcher, the daemons its validated profile
(`cardputer-full`, `t-embed-gfx`) already starts, `settings`, `wifi` (plus the
BQ27220 tools on the T-Embed) and the shell commands; `init_flash` is the
matching subset; `apps_sd` and `init_sd` are empty. Every other user app ships as
a `.dap` in the release catalogue, to be copied onto an SD card. See
[Releasing](../release.md).

## Worked example

Build and flash the CardPuter daily-driver image onto a board on
`/dev/ttyACM0`:

```bash
# 1. Make it the active profile (also sets .duneos_board to m5stack-cardputer):
python tools/dbt.py system use cardputer-default

# 2. Validate apps + permissions against the board before compiling anything:
python tools/dbt.py system check
#   Profile 'cardputer-default' → board 'm5stack-cardputer'
#     ✓ profile OK (22 apps in /bin, 4 on /sd)

# 3. See whether it will fit the sysbin partition:
python tools/dbt.py system size

# 4. Build every app, pack the image, flash it (uses .duneos_port):
python tools/dbt.py system flash

# 5. Copy the SD-side apps and write /sd/init.yaml onto the card:
python tools/dbt.py system deploy /run/media/$USER/SD
```

If the kernel on the device is older than `build-<board>/duneos.bin`, step 4 prints a
staleness warning — run `python tools/dbt.py flash kernel` as well. Everything
here is also driven from the interactive TUI (`python tools/dbt.py`), including
the profile picker — see [Build and flash](../build-and-flash.md).

## RAM budget gate

`dbt system size` also checks the profile's boot set against the board's RAM
(`tools/dbt/rambudget.py`). Capacity is the tracked, hand-edited
`boards/<board>/ram_budget.yaml` (exec pool, arena, captured pool, PSRAM, INTERNAL free
and largest at kernel ready, margins; each figure with its source and date, `null` =
not measured). A board with no file prints `RAM budget: board not measured` and passes.

Per app it reads the section headers and the embedded manifest of the built ELF:
exec = Σ `.text*`/`.literal*`, data = Σ `.rodata*`/`.data*`/`.bss*`, plus `heap_size`,
`stack_size` (the supervisor default when 0) and the load transient (section tables +
the larger of the manifest phase, raw + 2048 B cJSON allowance, and symtab + strtab + the
1020 B relocation chunk: the same figure as the kernel's `launch mem:`). Scenarios:

| Scenario | Apps | Gating |
| --- | --- | --- |
| S1 boot | every `init_flash` entry with `restart` other than `no` | yes |
| S2a background | S1 + `iconcache` (when in `apps_flash`) | no: `does not fit — the launcher will hand off` |
| S2b handoff | S1 without the launcher + `iconcache` | yes |

Checks: exec sum against the pool less 4 KiB; data + heap + stack + per-slot overhead +
the largest load transient against INTERNAL free + arena − captured pool less 8 KiB (on
a PSRAM board: no arena, so heap pools, stacks and transients, all from INTERNAL RAM; the data pool is in PSRAM); the largest arena block and the largest
heap block against what the board measured. A failing gate names the resource, the
scenario, the shortfall and the three largest contributors; an unbuilt service fails
with `unbuilt`; an unmeasured figure prints `not measured`. It is a tripwire, not a
proof of fragmentation behaviour: fill the `null` fields from `free` after a boot.

The kernel ([ADR 008](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/008-memory-fragmentation.md)
addendum) puts a per-app heap pool above 8 KiB in PSRAM on a PSRAM board. The gate
(`tools/dbt/rambudget.py`) still counts those pools against INTERNAL RAM there, so it
**over-counts** internal RAM on a PSRAM board; read a shortfall on one as an upper bound.

WiFi has two cases, because the launcher is never resident while a child app runs
([ADR 031](../../adr/031-navigation-stack-handoff.md) handoff). (a) A profile with `wpa_supplicant`
among its boot services: S1 also gates INTERNAL free (55 KiB, or the board's `wifi_min_free_internal`) and largest block (16 KiB)
against the floor `duneos_wifi_init()` refuses below (`drv_wifi.c`
`WIFI_INIT_MIN_FREE_INTERNAL`, `WIFI_INIT_MIN_LARGEST_BLOCK`). The anchor is
`wifi_baseline` in `ram_budget.yaml`: a boot measured on the board (`internal_free`,
`internal_largest`, the resident `apps`). An app in the profile but not in that boot is
charged its slot and every pool as if all of it landed in the general heap; for the measured
set itself the prediction is the measurement, and the headroom is printed.
(b) A profile that ships `wpa_supplicant` and the launcher: scenario **S3 WiFi up** is the
launcher loading again, after the user left the wifi app, beside the running `wpa_supplicant`
and WiFi stack. Its capacity is the board's, less `network.modes.sta.internal_bytes`, with the
largest block replaced by `network.modes.sta.internal_largest_after`. Each network figure
carries its source: `measured` (`free` with WiFi connected), `map`, `computed` or `estimate`.
Network figures may not be `null`; an estimate is charged and the row is labelled
`(estimate)`. A station-only profile with no `internal_largest_after` keeps the default
largest-block floor and prints `not measured` for that row. A profile that can bring up the
access point (an AP app, or a declared `ap` or `apsta` mode) fails the largest-block row as
`cost unknown` while its board has no `internal_largest_after` for that mode, unless the row is
an acknowledged shortfall.

### One network daemon at a time

On a board with no PSRAM the radio and the exec pool hold one network daemon, so
`dbt system size` adds a stage per daemon (`NET daemon wpa_supplicant (sta)` and
`NET daemon hostapd (ap)`): the boot services (`syslogd` included), the daemon with its mode's
network cost, and the largest of `launcher`, `settings`, `wifi` and `recover` that the profile
ships. `hostapd` is staged for every profile with a launcher, whether or not the profile ships it,
because the documentation has a person copy it to the card; a tree that has not built it prints
that and skips the stage. A PSRAM board has no stage: it keeps both.

The largest-block floor of the access-point stage is gated only where the board's `ram_budget.yaml`
has an `internal_largest_after` for the mode. Where it has none the row reads `not measured yet`
and gates nothing until a measurement on the device is recorded (a figure it does have is still gated, short by the exact
number of bytes); an estimate is never written in its place.

Each stage runs the checks above (the exec sum with its 4 KiB margin, INTERNAL RAM + arena, the
largest blocks, the network floor) and one more, **exec placement**: it replays the loader's
placement rule through the profile's boot, then the launcher leaving, the foreground app loading and
starting the daemon, leaving, the launcher returning and leaving, and the app being asked back. The
row compares the app's code with the largest free extent that load finds. A sum that fits can still
fail here, because where an app lands decides whether a bigger one loads later: that is how
Settings was refused on the CardPuter with 4 KiB of exec to spare. The model is `ExecPool` in
`tools/dbt/rambudget.py`, line for line the allocator of `kernel/duneos_loader/src/exec_pool.c`; a
host test replays the same trace (`tests/host/fixtures/exec_replay.txt`) through the C source.

The hostapd stage also replays four sequences, the profile's own boot first (`init_flash` order, the
services that leave included): launcher, Settings, access point on, launcher, Settings; the wifi
app starting `wpa_supplicant`; Open Wi-Fi after the access point; and the access point after the
station. One row names the tightest load, and a load that finds no extent is a row of its own. The
order matters: `splash` and `networking` load and leave, so a service that stays and loads between
them keeps their holes apart (the CardPuter profiles start `kb_iomatrix`, `usb_shell` and `syslogd`
first).

### Acknowledged shortfalls

A row that is short today for a reason a tracked change will fix is acknowledged in the
board's `ram_budget.yaml`, per profile and per row, so the gate stays red for everything else:

```yaml
known_shortfalls:
  - profile: cardputer-full
    row: "S3 WiFi up"            # the resource's name, or the start of the scenario's label
    reason: "..."
    tracked_by: shrink-launcher-stack
    measured: "board numbers"
```

All five keys are mandatory. An acknowledged row prints `⚠ short by N B ... (known, tracked by
<id>)` with the reason and the measurement and does not fail the gate; an unacknowledged `✗`
still does. An acknowledgement that no failing row matches any more prints `RAM budget notice:
... remove it`, so it cannot rot; the change that fixes the shortfall removes the entry.
Heap code in flash (see "Heap code runs from flash" in `kernel-internals.md`) lets WiFi start on
`cardputer-full`; the remaining CardPuter entries in `ram_budget.yaml` are `cardputer-net` rows.
