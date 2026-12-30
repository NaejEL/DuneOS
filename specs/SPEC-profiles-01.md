# SPEC — PROFILES-01: images made of three groups, and flash that no longer blocks

Status: DELIVERED
Blocking questions: none
Files scope: profiles/**, boards/m5stack-cardputer/board.yaml, tools/dbt/profile_groups.py, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/shell.py, tools/dbt/cli.py, tools/dbt/tests/**, tests/board/*.yaml, docs/dev/dbt/system-images.md, docs/dev/dbt/testing.md, docs/dev/build-and-flash.md, docs/dev/screenshots.md, docs/dev/writing-an-app.md, CHANGELOG.md, ROADMAP.md, specs/SPEC-profiles-01.md
Depends on:
Priority: 1
Delivered when: the board runs of "Board runs" pass on the CardPuter, the T-Embed and both RP2350 boards; the cycle never runs them.
Verified: factory-run-20261229-212933

## Context

Owner's agreement of 2026-12-29, four points:
1. A group promises only what exists on the board.
2. Profiles are made of two or three groups.
3. A board script declares the commands it needs.
4. Flash size no longer blocks.

Today there is one group, `cli-core` (52 members, 7 more commands excluded with a reason). It lists `sh`, which
needs PSRAM; `dbt` then removes it with a printed line. Five profiles exclude `edit` and `shot`, and three others
carry 15, 10 and 9 exclusions written for flash.

RAM: no kernel code, service or socket changes, so the static cost is 0 B. Commands use RAM only while they run.
`sh` stays off boards without PSRAM (ADR 074).

## Scope

### 1. Three groups replace `cli-core`

`cli-core` is deleted, with no alias. **New key for the owner to validate: `when:` in a group file.** It maps a
command to the board capabilities it needs, the same list as `capabilities:` in its manifest.

`profiles/groups/base.yaml`:

```yaml
name: base
description: "Files, text, processes, disks and system"
members:        # on every board
  [ls, cat, cp, mv, rm, mkdir, touch, sleep, head, tail, wc, grep, sed, find, df, du, free,
   ps, kill, killall, service, reboot, dmesg, logread, lsblk, mount]
when:           # only on a board that has it
  sh: [psram]
  edit: [display, input_events]
  umount: [sd_card]
  mkfs.vfat: [sd_card]
  usbmode: [usb_cdc]
  power: [wake_pin]
  companion: [companion]
excluded:       # unchanged: start-stop-daemon, rx, rb, stty, sha256sum, login, passwd, each with its reason
```

`profiles/groups/network.yaml`:

```yaml
name: network
description: "Links, WiFi and downloads; only for a board with a network"
members: [ifconfig, route, ifup, ifdown, wget, hostapd_cli]
when:
  ping: [net]
  iw: [wifi]
  wpa_cli: [wifi]
```

`profiles/groups/diagnostics.yaml`:

```yaml
name: diagnostics
description: "Pins, buses, input events and screen capture"
members: [gpioinfo, gpioget, gpioset]
when:
  i2cdetect: [i2c]
  i2cget: [i2c]
  i2cset: [i2c]
  i2ctransfer: [i2c]
  i2c_watch: [i2c]
  evtest: [input_events]
  shot: [screen]
```

- A `when:` command the board lacks was never promised, so nothing is printed.
- A command under `members:` that the board cannot run is an error.
- A `when:` that differs from the manifest is an error.

### 2. Profiles

Every non-recovery profile that starts a shell names `base` and `diagnostics`, and `network` when its board has one.
The `apps_sd` entries of `cli-core` go away, since nothing is left out of flash. Services, user apps, boot lists and
commands named outside the groups do not change.

| Profile | Before | After | Flash apps | SD apps | Gains in flash | Loses |
| --- | --- | --- | --- | --- | --- | --- |
| cardputer-default | cli-core less 2; SD cli-core | 3 groups | 55 → 57 | 6 → 4 | edit, shot (from SD) | — |
| cardputer-full | cli-core less 15; SD cli-core | 3 groups | 50 → 65 | 42 → 27 | iw, wpa_cli, ping, evtest, gpioinfo, gpioget, gpioset, i2cdetect, i2cget, i2cset, i2ctransfer, i2c_watch, du, shot, edit (from SD) | — |
| cardputer-release | cli-core less 10 | 3 groups | 53 → 63 | 0 | shot, edit, gpioinfo, i2cget, i2cset, i2c_watch, hostapd_cli, ifup, ifdown, wget (new) | — |
| cardputer-net | cli-core less 2 | 3 groups, less edit and shot | 58 | 0 | — | — |
| t-embed-default | cli-core less 2; SD cli-core | 3 groups | 51 → 53 | 8 → 6 | edit, shot (from SD) | — |
| t-embed-full | cli-core less 2; SD cli-core | 3 groups | 66 → 68 | 30 → 28 | edit, shot (from SD) | — |
| t-embed-gfx | cli-core less 2; SD cli-core | 3 groups | 65 → 67 | 7 → 5 | edit, shot (from SD) | — |
| t-embed-release | cli-core less 9 | 3 groups | 57 → 66 | 0 | edit, gpioinfo, i2cget, i2cset, i2c_watch, hostapd_cli, ifup, ifdown, wget (new) | — |
| guition-jc4880p443c-default | cli-core | 3 groups | 69 | 0 | — | — |
| kincony-a16-default | cli-core | 3 groups | 48 | 0 | — | — |
| lilygo-t-watch-2020-v1-default | cli-core | 3 groups | 69 | 0 | — | — |
| m5stack-core-default / -led / -netram | cli-core | 3 groups | 72 / 75 / 74 | 0 | — | — |
| waveshare-rp2350-lcd-147-default / -bench | cli-core | base, diagnostics | 48 → 42 / 53 → 47 | 0 | — | ifconfig, route, ifup, ifdown, wget, hostapd_cli: no network on this board |
| waveshare-rp2350-touch-lcd-28-default | cli-core | base, diagnostics | 55 → 49 | 0 | — | the same six |
| both `-recovery`, three devkits | no group | unchanged | — | — | — | — |

The one exclusion left is in `cardputer-net`: that image drives neither the screen nor the keyboard. The release
images gain `edit`, which `test_release_profiles.py` kept out "until the owner decides"; approving this table is that
decision.

### 3. A board script declares its commands

**New top-level key for the owner to validate: `needs:`**, a list of command names.

```yaml
description: Commands and pipelines start with 13 files in /tmp ...
needs: [sh]
steps:
```

Before step 1, `dbt shell script` looks on the connected board for each name in `/bin`, `/sd/bin` and `/sd/apps`. It
uses shell built-ins only and never runs the command. If one is missing, it prints the script and the missing names,
runs no step and exits 125.

A script lists every command that not all boards have, meaning any command outside the `members:` of `base`. First
cases:
- `tmp-many-files.yaml`: `[sh]`
- `cat-ctrlc-uart.yaml`: `[ping, stty]`
- `sd-own-write.yaml`: `[sha256sum, umount]`

About 80 of the 158 scripts get the line. The `# Profiles:` comment and its test stay.

### 4. Flash size

- `boards/m5stack-cardputer/board.yaml` gets `sysbin_size_kb: 3072`, an existing key. `/data` goes from 5.4 to
  3.4 MiB. The KinCony keeps 1 MiB.
- Under the 10 % margin, `dbt system size` warns and passes.
- `dbt system size` and `dbt system flash` refuse only an image that does not fit, and both say what to do:

```
the image needs 2150 KiB, the sysbin partition of m5stack-cardputer has 1024 KiB
flash left: 4544 KiB (1 MiB stays for /data)
set `sysbin_size_kb: 3072` in boards/m5stack-cardputer/board.yaml, flash the kernel, then the system image; /data is lost, save it first
```

The value is the image plus the margin, rounded up to a whole MiB, and never more than the generator accepts.

## Acceptance criteria

Tests run through `python3 tools/dbt.py test`.

- [ ] AC1 — `profiles/groups/` holds exactly `base.yaml`, `network.yaml` and `diagnostics.yaml` with the contents above. `git grep cli-core -- profiles tools tests/board docs/dev` finds nothing, test fixtures aside.
- [ ] AC2 — A pytest shows every command of `apps/system/bin` in exactly one group or under `excluded:` with a reason, and every `when:` equal to the manifest's `capabilities`. A planted mismatch fails it.
- [ ] AC3 — Pytests on planted groups: a `when:` command the board lacks is absent from the expansion and prints nothing; a `members:` command the board cannot run makes `dbt system check` exit non-zero, naming group, command and capability; `exclude:` accepts a `when:` command.
- [ ] AC4 — Expanding every tracked profile gives the counts, gains and losses of the table. For the profiles shown unchanged, the lists equal those of `main` (the verifier compares both trees).
- [ ] AC5 — A pytest shows that every non-recovery profile with a shell names `base` and `diagnostics`, names `network` if and only if its board has the `net` capability, and that only `cardputer-net` has an `exclude:`.
- [ ] AC6 — `sh` is in no CardPuter, M5Stack Core, KinCony or RP2350 image, and is in every image with a shell on a PSRAM board (pytest).
- [ ] AC7 — `dbt system check` passes for every tracked profile (existing test).
- [ ] AC8 — Pytests on `needs:`: a valid list parses; a non-list, an empty name, a repeat or a name with a space or `/` is refused; `--check` validates it without a port.
- [ ] AC9 — With the in-memory board: a missing command gives exit 125, names the script and the command, and sends no step; a command found only in `/sd/bin` is accepted; a script without `needs:` behaves as before; the lookup works on a board with no `ls`.
- [ ] AC10 — A pytest fails when a tracked board script uses, in a step whose status is neither `any` nor 127, a command of `apps/system/bin` that is neither in the `members:` of `base` nor in its `needs:`. A planted case proves it.
- [ ] AC11 — An image that fits below the margin makes `dbt system size` print a warning with the free blocks and exit 0. An unbuilt app still fails.
- [ ] AC12 — An image that does not fit makes `dbt system size` and `dbt system flash` fail before any port is opened, with the size needed, the flash left and the `sysbin_size_kb` to set. Setting that value makes the same image fit (pytest). When no accepted value is enough, the message says so and gives none. When `board.yaml` already declares a larger value than the generated `partitions.csv`, it says to regenerate instead.
- [ ] AC13 — The generator gives the CardPuter `sysbin` at 0x190000, size 0x300000, and `userdata` at 0x490000, size 0x370000. The KinCony's table is unchanged (pytest).
- [ ] AC14 — `python3 tools/dbt.py flash kernel --build-only` passes for the CardPuter with no new warning. `dbt system size` exits 0 for every profile of the boards in CI's `profile-pack` job, RAM gate included. `python3 tools/dbt.py ram-ledger static --check` stays green.

### Board runs

1. **CardPuter, new partition table.** Save `/data` to the SD card. Flash the kernel, then `cardputer-full`. Put `/data` back.
   - WiFi joins without retyping the key, and `df` shows 3 MiB for `/`.
   - `system deploy`, then `smoke`, `linux-02-commands`, `linux-02-commands-net` and `hal-ll-gpio` pass.
   - `tmp-many-files` is refused, naming `sh`.
2. **T-Embed, system image only (`t-embed-full`).** `smoke`, `linux-02-commands` and `tmp-many-files` pass.
3. **Both RP2350 boards, system image only.** `smoke` passes; `linux-02-commands-net` is refused, naming the network commands.

The Guition, M5Stack Core, T-Watch and KinCony images keep the same commands: no run.

## Out of scope

- The `sysbin` of every other board, and the recovery and devkit profiles.
- Any new `dbt` command, manifest field or `board.yaml` field.
- Kernel code, the ABI and generated files.
- Moving user apps between flash and SD.
- `boards/m5stack-core/board.yaml` and delivered specs that mention `cli-core` in a dated note.

## Risks

- **`/data` is lost on the CardPuter at the first boot of the new kernel**, because `userdata` moves from 0x290000 to 0x490000. It also hits anyone who updates from the web page. The changelog says so and gives the order: kernel, then system image.
- **System image flashed before the kernel:** a 3 MiB image written over the old table overwrites the old `/data`. `system flash` only warns that the kernel is stale.
- **The CardPuter release image grows** from 2.6 to 4.6 MiB, since it is padded to the end of `sysbin`.
- **Old programs on a card:** `needs: [sh]` accepts an old `sh.dap` left in `/sd/bin` of a CardPuter. `system deploy` removes the ones it recorded.
- **`linux-02-commands` is refused on the RP2350 boards**, since it uses `ifconfig` and `route`.
- **`pwr-03-ram.yaml` must grow:** a test requires it to start every program of `cardputer-release`.

## Open questions

- Q1 — How does a group say that a command depends on the board? (a) The `when:` key above: the file shows the condition, and a test keeps it equal to the manifest. (b) No new key: the manifest alone decides, and only the printed line goes; the file still lists `sh` without a condition. (c) Conditional commands leave the groups and each profile names them: no new key, but up to nine names per profile.
  Default: (a), the only one where the group file itself is true and the profiles stay at three lines.
  Answer: (a), the `when:` key (owner, 2026-12-29).
- Q2 — The new CardPuter commands also fit in today's 1 MiB: about 208 of 256 blocks for `cardputer-full`, margin kept. Go to 3 MiB now, or when an image needs it?
  Default: now, as agreed; `/data` is lost once, with a planned save.
  Answer: now (owner, 2026-12-29).
- Q3 — `sha256sum` and `stty` are left out as "serial deploy tools", not for flash. Put them in `base`? The three `sd-own` scripts would then run on every board with a card, without copying `sha256sum` by hand.
  Default: no, the contents stay as they are and `needs:` covers the scripts.
  Answer: no (owner, 2026-12-29).
