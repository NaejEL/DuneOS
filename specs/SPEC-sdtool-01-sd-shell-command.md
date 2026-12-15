# SPEC — SDTOOL-01: `sd`, a diskpart-like shell command for the SD card, and FORMAT on an unmountable card

Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/sd/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/vfs.h, kernel/duneos_kernel/src/sd_admin.c, kernel/duneos_kernel/include/duneos/sd_admin.h, kernel/duneos_kernel/include/duneos/sd_ioctl.h, kernel/duneos_kernel/src/drivers/storage/drv_sdctl.c, kernel/duneos_kernel/CMakeLists.txt, apps/user/settings/settings.c, apps/user/settings/settings_model.c, apps/user/settings/settings_model.h, apps/user/settings/duneos.yaml, profiles/cardputer-*/profile.yaml, profiles/t-embed-*/profile.yaml, tests/host/Makefile, tests/host/.gitignore, tests/host/test_sd_admin.c, tests/host/test_sd_cli.c, tests/host/test_settings_model.c, tools/dbt/tests/test_sd_admin_source.py, tools/dbt/tests/test_sd_bin_in_profiles.py, tools/dbt/tests/test_bin_args_need_fs_read.py, tools/dbt/tests/test_flashimg_profile.py, docs/adr/055-sd-card-administration.md, docs/dev/sd-card-admin.md, docs/dev/port-inventory.md, docs/user/sd-card.md, docs/user/running-apps.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, specs/SPEC-sdtool-01-sd-shell-command.md
Depends on: SPEC-settings-05-sd-card-panel (merged, its board run is still open), SPEC-mtp-02 (merged)
Priority: 1
Delivered when: the board runs below are recorded in ROADMAP §6 "Pending board runs". (a) CardPuter, with the card that cannot be mounted today: `sd info` reports `unmountable`; `sd format --yes` exits 0; `ls /sd` then lists the empty root; `sd info` reports `mounted` with FAT type, size, free space and cluster size. (b) Both boards: with an MTP session open on the PC, `sd eject`, `sd remount` and `sd format --yes` each exit non-zero with the MTP holder named, and `sd info` shows the MTP session. (c) Both boards: `sd eject` → `sd remount` → `sd info`, with the T-Embed display and CC1101 still working after each step. (d) Both boards: `sd format --yes` run from `usb_shell` with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed, with no watchdog reboot and no stack watchpoint hit (LEG-37: the format now runs on the shell's task).
Verified: factory-run-20261215-173434

## Context

- **Today the only format path is Settings.** Settings → SD card → Format calls `ioctl("/dev/sdctl", SDCTL_FORMAT, 0)` (`apps/user/settings/settings.c:864-881`). On 2026-12-15 the CardPuter launcher could not start (MEM-01), so that path was not reachable at all.
- **FORMAT refuses any card that is not mounted, at two levels.**
  - `sd_admin_decide()` returns `-ENODEV` for EJECT and FORMAT when `!st->mounted` (`kernel/duneos_kernel/src/sd_admin.c:38`).
  - `duneos_vfs_sd_format()` does nothing unless `s_sd_mounted`. It calls `esp_vfs_fat_sdcard_format` on the mounted volume only (`vfs.c:518-542`).
  - The result: a card whose FAT cannot be read, which is exactly the card that needs a format, can never be formatted from the device.
- **Mounting and SD states.**
  - `sd_mount_card()` mounts with `format_if_mount_failed = false` (`vfs.c:368-372`) and logs `SD mount failed: %s` (`vfs.c:377`). This is the path the boot mount and REMOUNT both use.
  - The states are `SDCTL_STATE_NO_CARD 0` / `MOUNTED 1` / `EJECTED 2` (`sd_ioctl.h:32-34`). A failed boot mount leaves `NO_CARD`, so "no card" and "card present, filesystem unreadable" cannot be told apart.
- **`sdctl_info_t` layout** (`sd_ioctl.h:45-57`): 56 bytes. `reserved1[4]` sits at offset 52, which is 4-byte aligned. A `uint32_t` can replace it without changing the layout.
  - The label comes from `BS_VolLab` read by `sd_admin_boot_label()`, because `FF_USE_LABEL` is not set (ADR 055 "Label and FAT type").
  - The struct has no cluster-size field.
- **Guards that must stay:**
  - Precedence in `sd_admin_decide`: EACCES → ENODEV → EALREADY → EBUSY (usb.msc registered or host owns the card, MTP session open, open handles, another operation running).
  - The ledger, plus the MTP exclusion under the ledger lock (ADR 055).
  - Every SD command goes through `sd_transaction_guarded()`, which wraps each transaction in the `"sd/xfer"` liveness section (`vfs.c:306-328`, BRICK-01).
  - No admin path calls `spi_bus_free`. `tools/dbt/tests/test_sd_admin_source.py` pins this, along with exactly two `spi_bus_free` calls and `DUNEOS_ABI_VERSION 6`.
- **Permissions.**
  - `/dev/sdctl` needs FS_READ to open (`fs_perm.c:87`). Every action also needs FS_WRITE, checked at call time (`drv_sdctl.c:18-36`).
  - A bin that reads argv through `duneos_bin_args` must declare FS_READ. `tools/dbt/tests/test_bin_args_need_fs_read.py` enforces this automatically for any new bin.
- **Bin conventions.**
  - Reference bin: `apps/system/bin/usbmode/usbmode.c` (argv buffer on the stack, `duneos_bin_err`). Exit status is set with `duneos_exit(code)`, as `apps/system/bin/cat/cat.c:38` does; the shell reads it back via `duneos_loader_get_captured_exit_code()` into `$?`.
  - An app directory compiles every `.c` it holds (see `apps/system/iconcache/iconcache_scan.c`, which `tests/host/test_iconcache_scan` tests on the host).
  - No shell builtin or app is named `sd` today.
- **Images.**
  - `/init.yaml.safe` starts only the console shell and uses the same flash `/bin` as the normal boot (`tools/dbt/flashimg.py:487-521`). So "in the safe-mode image" means "in `apps_flash`".
  - SD boards: CardPuter, T-Embed, esp32s3/c3/p4 devkits (their profiles have `apps_flash: []`). kincony-A16 has `has_sd: false`.
- **Docs and settings.**
  - No user page lists shell commands. `docs/user/sd-card.md` ("The SD card in Settings") and `docs/dev/sd-card-admin.md` exist.
  - Settings: `sm_sd_actions()` offers Eject and Format when mounted, Remount otherwise. `sm_sd_state_text()` maps unknown states to `"no card"` (`settings_model.c:342-370`).
- The rgkb index is fresh. No rgkb note covers this area.

## Scope

1. **New captured bin `apps/system/bin/sd/`** with these subcommands:
   - `info`: state, card name, capacity, FS size, free space, FAT type, cluster size, label, USB holder (MSC owns, usb.msc built in, MTP session), open handles.
   - `eject`
   - `remount`
   - `format [--label NAME] [--yes]`: without `--yes`, prints what would be erased and does not call FORMAT.
   - `check`: read-only sanity check (mounted, and the `/sd` root can be listed).
   - Behaviour: a clear message for every errno that SDCTL can produce, exit status 0 on success and non-zero otherwise.
   - Constraints: FS_READ|FS_WRITE in the manifest, args read through `duneos_bin_args`, no pthread, no static mutable buffers, every fd and dir it opens is closed.
   - The argument parsing, message mapping and info rendering live in an ESP-IDF-free, libdune-free unit that the host suite tests.
2. **Kernel: FORMAT on a card that is present but cannot be mounted.**
   - FORMAT is no longer refused with ENODEV just because nothing is mounted. The card is brought up raw, formatted and mounted.
   - ENODEV remains only when no card answers.
   - All existing EACCES/EBUSY guards are kept.
   - Every SD command of the new path goes through `sd_transaction_guarded`.
   - A new state `SDCTL_STATE_UNMOUNTABLE` (value 3, appended) is reported when a card answered but its filesystem did not mount, at boot or on remount.
   - `cluster_bytes` replaces `reserved1` at the same offset.
   - FORMAT's `arg` becomes an optional label pointer; `0` keeps today's behaviour.
3. **Settings SD panel:** in the `unmountable` state it shows "unmountable" and offers Remount and Format.
4. **Profiles:** `sd` is added to `apps_flash` of every CardPuter and T-Embed profile, including `*-recovery`, which covers `/init.yaml.safe`. A pytest guard keeps it there.
5. **Tests:** host C tests and pytest guards, as listed in the acceptance criteria.
6. **Docs, in the same change:** docs/user, docs/dev, an ADR 055 addendum, ROADMAP (item plus pending board-run row), CHANGELOG.

## Acceptance criteria

- [ ] **AC1 — Manifest.** `apps/system/bin/sd/duneos.yaml` declares `name: sd` and `permissions: 96` (FS_READ|FS_WRITE), with no `heap_size`, so the bin runs captured.
  - Verify: an assertion added to `tools/dbt/tests/test_sd_admin_source.py` reads the manifest from the git index.
  - Verify: `tools/dbt/tests/test_bin_args_need_fs_read.py` passes with `apps/system/bin/sd` among `ARG_READING_APPS`.
- [ ] **AC2 — Captured-bin contract.** No `.c` file under `apps/system/bin/sd/` contains `pthread_create`, and none defines a non-`const` `static` object at file or block scope.
  - Verify: a pytest in `test_sd_admin_source.py` reading the index.
  - Verify: the same test has a self-proof case that goes red on an injected `static char buf[64];`.
- [ ] **AC3 — Apps build.** `python3 tools/dbt.py buildall` succeeds and builds `sd` with no unresolved import. This includes the LOADER-01 `symcheck` against the `SYM`/`SYM_P` rows of `symbols.c`.
- [ ] **AC4 — Argument parsing.** `tests/host/test_sd_cli.c`, compiled from the shipped `apps/system/bin/sd/sd_cli.c` (or the shipped pure unit the bin uses), asserts:
  - no argument, an unknown subcommand, an extra argument, `--label` with no value, and a label longer than 11 characters → usage error with exit code 2;
  - `info`, `eject`, `remount`, `check` → the matching command;
  - `format` with no `--yes` → dry run, no FORMAT requested, exit 2;
  - `format --yes`, `format --label X --yes` and `format --yes --label X` → FORMAT with the same label in both orders.
- [ ] **AC5 — Message mapping.** The same host test asserts that the message function, given (operation, errno, `sdctl_info_t`), returns a text containing:
  | Input | Required substring |
  | --- | --- |
  | EBUSY + `SDCTL_USB_MSC_OWNS` | `USB host` |
  | EBUSY + `SDCTL_USB_MSC_BUILT` | `usb.msc` |
  | EBUSY + `SDCTL_USB_MTP_SESSION` | `MTP session` |
  | EBUSY + `open_handles = 3` | `3` and `open` |
  | EBUSY with no holder | `another SD operation` |
  | ENODEV | `no card` |
  | EACCES | `permission` |
  | EALREADY | `already mounted` |
  | EIO on remount with state `UNMOUNTABLE` | `sd format` |
  | ENOENT on opening `/dev/sdctl` | `no SD slot` |

  The same message function also has non-empty, distinct texts for ETIMEDOUT, ENOMEM, EINVAL, EFAULT and ENOTTY. Any failure maps to exit status 1 and success to 0.
- [ ] **AC6 — `sd info` rendering.** Host test asserts that the rendering of an info struct:
  - prints `unmountable` for state 3, `mounted` for 1, `ejected` for 2 and `no card` for 0;
  - prints the cluster size when `cluster_bytes > 0`;
  - prints `none` for an empty label;
  - prints the holder line from the `usb` flags.
- [ ] **AC7 — ABI-neutral struct change.** In `sd_ioctl.h`, `SDCTL_STATE_NO_CARD/MOUNTED/EJECTED` keep 0/1/2 and `SDCTL_STATE_UNMOUNTABLE` is 3. `sdctl_info_t` gains `uint32_t cluster_bytes` at offset 52 and `sizeof(sdctl_info_t) == 56`.
  - Verify: `_Static_assert`/assertions in `tests/host/test_sd_admin.c`.
  - Verify: `test_the_abi_did_not_move` still pins `DUNEOS_ABI_VERSION 6`.
  - Verify: `test_the_node_adds_no_export` still passes.
- [ ] **AC8 — Decision.** `tests/host/test_sd_admin.c` asserts:
  - `sd_admin_decide(SD_ADMIN_FORMAT, …)` with `mounted = false` and no other blocker returns 0, not `-ENODEV`;
  - with `mounted = false` plus `permitted = false` → `-EACCES`;
  - with `mtp_session` → `-EBUSY`;
  - with `msc_registered` or `msc_host_owns` → `-EBUSY`;
  - with `op_in_progress` → `-EBUSY`;
  - EJECT with `mounted = false` still returns `-ENODEV`, and REMOUNT with `mounted = true` still returns `-EALREADY`.
- [ ] **AC9 — Unmounted format sequence, with the card layer stubbed.** A host test drives the IDF-free unit that implements FORMAT when nothing is mounted, using injected card operations (bring-up, mkfs, mount), and asserts:
  - (a) card answers, filesystem unreadable → mkfs, then mount, are called in that order; rc 0; resulting state `MOUNTED`.
  - (b) no card answers → `-ENODEV`; mkfs is never called; state unchanged.
  - (c) mkfs fails → negative errno; state `UNMOUNTABLE`.
  - (d) mount after mkfs fails → negative errno; state not `MOUNTED`.
  - (e) card answers and its filesystem is valid (ejected card) → still formatted; rc 0.
- [ ] **AC10 — State classification.** A host test asserts the mapping from mount outcome to state:
  - a card answered but the filesystem did not mount → `UNMOUNTABLE`, both at boot and on remount;
  - no card answered → `NO_CARD` at boot, and the prior state (`EJECTED` or `UNMOUNTABLE`) is kept on a remount;
  - a successful mount → `MOUNTED`.
- [ ] **AC11 — Source guards on `vfs.c`** (pytest, git index, comments stripped):
  - every `sdmmc_host_t` initialised in `vfs.c` sets `do_transaction = sd_transaction_guarded` (BRICK-01 liveness);
  - the mount used at boot and by REMOUNT keeps `format_if_mount_failed = false`, so a card is never formatted without an explicit FORMAT;
  - every function of the new format path is added to `ADMIN_FUNCTIONS`, so no `spi_bus_free` appears in it;
  - `test_vfs_keeps_exactly_its_two_bus_frees` still passes;
  - each guard has a self-proof case that goes red on an injected violation.
- [ ] **AC12 — Label.**
  - `SDCTL_FORMAT` with `arg == 0` formats without a label (Settings' existing call is unchanged).
  - With a non-zero `arg`, the kernel checks the pointer with `duneos_supervisor_check_user_ptr` (`EFAULT` otherwise), validates the label (1-11 characters from `[A-Za-z0-9 _-]`, stored upper-cased; `-EINVAL` otherwise) and writes it so that `sd_admin_boot_label()` reads it back.
  - Verify: a host test round-trips the validator and the boot-sector label writer through `sd_admin_boot_label()`, including the rejected cases.
- [ ] **AC13 — Kernel build.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning with `.duneos_board` set to `m5stack-cardputer` and again with `lilygo-t-embed-cc1101`.
- [ ] **AC14 — Settings model.** `tests/host/test_settings_model.c` asserts that `sm_sd_actions(SDCTL_STATE_UNMOUNTABLE, out)` returns 2 with `SM_SD_REMOUNT` and `SM_SD_FORMAT`, and that `sm_sd_state_text(SDCTL_STATE_UNMOUNTABLE)` is `"unmountable"`. The existing cases for states 0-2 are unchanged.
- [ ] **AC15 — Profiles.** The new `tools/dbt/tests/test_sd_bin_in_profiles.py`, reading `profiles/*/profile.yaml` and `boards/*/board.yaml` from the git index, asserts that every profile whose board has an SD slot (`board_facts.has_sd`) and whose `apps_flash` is non-empty lists `sd`.
  - The test must name at least `cardputer-recovery` and `t-embed-recovery`, so the suite cannot pass vacuously.
  - It has a self-proof case that removes `sd` from one profile and goes red.
- [ ] **AC16 — Docs.**
  - `docs/user/sd-card.md` documents `sd info|eject|remount|format|check` and the exit statuses.
  - `docs/user/running-apps.md` mentions `sd`.
  - `docs/dev/sd-card-admin.md` documents `SDCTL_STATE_UNMOUNTABLE`, `cluster_bytes`, the FORMAT label argument and the unmounted-format path.
  - `docs/adr/055-sd-card-administration.md` has a section titled `Addendum — SDTOOL-01`.
  - `docs/dev/port-inventory.md`'s `vfs.c` row names the ESP-IDF calls the new path adds, and `python3 tools/dbt.py port-inventory --check` passes.
  - `ROADMAP.md` has an `SDTOOL-01` item and a row in §6 "Pending board runs".
  - `CHANGELOG.md` has an `SDTOOL-01` entry.
  - `mkdocs build --strict` passes, if mkdocs is part of `dbt test`; otherwise the `mkdocs.yml` nav entries resolve to existing files.
- [ ] **AC17 — Gates.** `make -C tests/host test` passes with `test_sd_cli` listed in `TESTS` and its binary in `tests/host/.gitignore`. `python3 tools/dbt.py test` exits 0.

## Out of scope

- bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`), `tools/duneos-bspgen.py` and `board.yaml`.
- `DUNEOS_ABI_VERSION`: no bump. Appending a state value and reusing `reserved1` (same offset, same size) do not change the layout. `duneos_api_t` and `symbols.c` are unchanged.
- `sdkconfig.defaults`. In particular, `CONFIG_FATFS_USE_LABEL` stays unset.
- The root-directory volume-label entry, which Windows Explorer reads: only `BS_VolLab` is written.
- Partitioning, exFAT, full surface scans and an `fsck`-style repair. `sd check` is read-only and does not detect a FAT that lists garbage names it can still read.
- `tools/dbt/flashimg.py`: `sd` is not force-added to `/bin` the way the safe shell is.
- The devkit profiles (`apps_flash: []`, bring-up on purpose) and `kincony-a16-default` (no SD slot).
- MEM-01 (the CardPuter launcher failing to start), `/sd/board.info` rewriting, re-registering USB MSC after a remount, `logd`/`iconcache` directory re-creation (ADR 055 Consequences).
- `CLAUDE.md` (its "bin/ (30 commands)" count is already stale; not this spec's concern).

## Risks

- **Stack depth on the shell task (LEG-37).** A captured bin's FORMAT runs the raw bring-up, `f_mkfs` and the mount on the calling shell's stack, where Settings ran it on its own task. This is a deeper path on a 3-4 KiB-class stack that no host gate can measure. Board run (d) with the end-of-stack watchpoint is the only check.
- **Watchdog during a long format.** sdspi's busy poll does not yield, and `f_mkfs` on an 8 GB or larger card writes megabytes. SETTINGS-05 AC16 (format with no watchdog reboot) is itself still unrun on a board. The liveness guard bounds each command, but the time the idle task spends starved is not bounded.
- **Accidental auto-format.** Any path that sets `format_if_mount_failed = true` on the boot or remount mount would silently erase a user's card. AC11 pins this.
- **Telling no-card from unmountable.** The distinction rests on which ESP-IDF error the mount returns (card init failure vs `f_mount` failure, `ESP_FAIL`). A misclassification shows "unmountable" for an empty slot, or the reverse; board run (a) checks the real case.
- **ESP-IDF mount-context leak.** When the remount inside a format fails, ESP-IDF frees the card but keeps its context entry (ADR 055 Consequences). Repeated failed attempts on a bad card may exhaust the `FF_VOLUMES` slots until reboot.
- **Heap.** The raw bring-up and mount allocate the FATFS object and an mkfs work buffer in the kernel heap. The CardPuter has about 50-80 KiB free and no PSRAM.
- **Existing tests change meaning.** Any `test_sd_admin.c` case that expects FORMAT unmounted → `-ENODEV` must change. That change is intended and must not be read as a regression.
- **Older Settings binaries** (built before this change) render state 3 as "no card" and offer only Remount. They degrade without crashing.
- **Sysbin size.** One more `.dap` in `cardputer-full`/`-release`/`t-embed-gfx` could cross the `dbt system size` margin.
- **Concurrent MTP.** OpenSession during a format must still get `Device_Busy` through the existing ledger-lock exclusion. The new path must raise the operation flag through `sd_admin_begin` exactly as the mounted path does.

## Open questions

- Q1 — What is the command's name: `sd`, `sdctl`, or `diskpart`?
  Default: `sd`. It is short to type on a CardPuter, and no builtin, bin or app uses that name.
  Answer: `sd`. It is short to type on a CardPuter, and no builtin, bin or app uses that name. (default applied automatically)
- Q2 — Which exit statuses?
  Default: 0 on success; 1 when an operation is refused or fails; 2 for a usage error, including `format` without `--yes`. This follows the common Unix convention, and `$?` lets a script tell "refused" from "not confirmed".
  Answer: 0 on success; 1 when an operation is refused or fails; 2 for a usage error, including `format` without `--yes`. This follows the common Unix convention, and `$?` lets a script tell "refused" from "not confirmed". (default applied automatically)
- Q3 — How is `--label` carried and stored: (a) FORMAT's `arg` points to a label and the kernel writes `BS_VolLab`; (b) enable `CONFIG_FATFS_USE_LABEL` and use `f_setlabel`; (c) drop `--label`?
  Default: (a). No Kconfig change; `arg == 0` keeps Settings' call valid; and `SDCTL_GET_INFO` already reads `BS_VolLab`, so `sd info` shows what was written.
  Answer: (a). No Kconfig change; `arg == 0` keeps Settings' call valid; and `SDCTL_GET_INFO` already reads `BS_VolLab`, so `sd info` shows what was written. (default applied automatically)
- Q4 — In the `unmountable` state, should `card_bytes` and `card_name` be reported?
  Default: yes, when the raw bring-up obtained the CSD/CID. Otherwise 0/empty, and `sd info` prints `unknown`.
  Answer: yes, when the raw bring-up obtained the CSD/CID. Otherwise 0/empty, and `sd info` prints `unknown`. (default applied automatically)
- Q5 — Where does the cluster size go?
  Default: `uint32_t cluster_bytes` replaces `reserved1[4]` at offset 52. The layout is unchanged and there is no ABI bump. The value is 0 when nothing is mounted.
  Answer: `uint32_t cluster_bytes` replaces `reserved1[4]` at offset 52. The layout is unchanged and there is no ABI bump. The value is 0 when nothing is mounted. (default applied automatically)
- Q6 — Which profiles get `sd`?
  Default: every CardPuter and T-Embed profile (9 files), recovery ones included. Not the devkit bring-up profiles (`apps_flash: []`), and not kincony-A16 (no SD slot).
  Answer: every CardPuter and T-Embed profile (9 files), recovery ones included. Not the devkit bring-up profiles (`apps_flash: []`), and not kincony-A16 (no SD slot). (default applied automatically)
- Q7 — Should `flashimg.py` force `sd` into `/bin` for `/init.yaml.safe`, the way it does for the safe shell?
  Default: no. The safe init shares the flash `/bin`, so listing `sd` in `apps_flash` already covers it. The AC15 guard is cheaper than new staging logic.
  Answer: no. The safe init shares the flash `/bin`, so listing `sd` in `apps_flash` already covers it. The AC15 guard is cheaper than new staging logic. (default applied automatically)
- Q8 — How far does `sd check` go?
  Default: in scope, read-only. It reports whether `/sd` is mounted, opens the root, counts the entries, closes it, and exits 1 if not mounted or unreadable. It makes no FAT-consistency claim.
  Answer: in scope, read-only. It reports whether `/sd` is mounted, opens the root, counts the entries, closes it, and exits 1 if not mounted or unreadable. It makes no FAT-consistency claim. (default applied automatically)
- Q9 — Should FORMAT of a card that is present, not mounted and has a valid FAT (for example an ejected card) format it?
  Default: yes. FORMAT is an explicit request to erase, and asking for a remount first would be surprising.
  Answer: yes. FORMAT is an explicit request to erase, and asking for a remount first would be surprising. (default applied automatically)
- Q10 — What does Settings' format confirmation title say when the card size is unknown?
  Default: `Erases everything`, without a size. If `sm_sd_format_title` must change for this, the change is limited to the `card_bytes == 0` case.
  Answer: `Erases everything`, without a size. If `sm_sd_format_title` must change for this, the change is limited to the `card_bytes == 0` case. (default applied automatically)
- Q11 — No "shell commands" user page exists. Where are the user docs?
  Default: a `sd` section in `docs/user/sd-card.md`, with its nav title in `mkdocs.yml` changed from "The SD card in Settings" to "The SD card", plus one line in `docs/user/running-apps.md`. No new page.
  Answer: a `sd` section in `docs/user/sd-card.md`, with its nav title in `mkdocs.yml` changed from "The SD card in Settings" to "The SD card", plus one line in `docs/user/running-apps.md`. No new page. (default applied automatically)
- Q12 — What does the dry-run (`format` without `--yes`) show for a card it cannot mount?
  Default: card name and capacity when known, FAT type, label and used space when mounted, and always the line `All data on the card will be erased; add --yes to proceed.`
  Answer: card name and capacity when known, FAT type, label and used space when mounted, and always the line `All data on the card will be erased; add --yes to proceed.` (default applied automatically)
