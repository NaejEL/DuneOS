# ADR 080 — Per-app data directories: `share/<app>/`, in flash or on the SD, looked up SD first

**Status:** Proposed · 2026-12-20

## Context

`duneos.yaml` accepted `data: [{src, dst}]`, and `dbt deploy` copied `src` onto the SD at
`/sd/<dst>`. The only in-tree user, `i2cscope`, then hard-coded `/sd/` plus its own folder name. Two gaps:

- An app in a profile's `apps_flash` got no data. A board with no card (the M5Stack Core, a 1 MiB
  sysbin) could ship none.
- `data:` did not accept `$SDK/` or `$ROOT/`, so an SDK asset could not be declared.

An app also had no way to know its own name at run time, and the natural helper name,
`duneos_data_path()`, is taken by writable state in `/data/<app>/` (DATA-01).

An ET_REL app's `.rodata` is resident RAM while it runs, so an asset is a file read or served in
chunks, never a table compiled into an image.

## Decision

**One data directory per app: `share/<app>/`.** An app named `<app>` owns it. It is installed in
the sysbin as `/share/<app>/` or on the SD as `/sd/share/<app>/`. The names already used directly
under `share/` are reserved (`icons`, `wallpapers`, `themes.bin`): they are system-wide shared
data with their own rendering pipelines, and an app may not take them.

**Lookup, in libdune, allocation-free.** `duneos_share_path(app, file, out, outsz)` writes the
first of `/sd/share/<app>/<file>` and `/share/<app>/<file>` that exists as a regular file, and
`duneos_share_dir(app, index, out, outsz)` the `index`-th directory that exists, so an app can list
both places and let the SD name win. An absent or failing SD falls through to flash. The search
order is the carousel's for icons ([ADR 023](023-app-icon-assets.md)). `DUNEOS_SHARE_PATH` and
`DUNEOS_SHARE_DIR` pass the app's own name, which `dbt build` defines as `DUNEOS_APP_NAME` for the
app's sources only; the libdune archive is built once per flag set and never sees it. No kernel
export, no ABI change; the caller needs FS_READ.

**`data:` declares content, dbt decides the place.** Each entry is `{src, dst?}`: `src` is an
app-relative path, `$SDK/…` or `$ROOT/…` (a file, a directory kept with its layout, or a glob), `dst`
an optional sub-directory under `share/<app>/`. The placement follows the app: `apps_flash` into the
sysbin, `apps_sd` onto the SD. A profile key `data_on_sd: [app, …]` sends a flash app's data to the
SD instead, the ASSETS-01 choice for data the app can run without. The old meanings of `dst`
(absolute, `sd/…`, the app's own name) are refused by name, not translated. `data` is dbt-only: it
does not travel in the embedded manifest.

**Budgets.** The sysbin fit gate packs the staged tree, data included, with the 10 % block margin,
and `dbt system size` reports each app's data bytes and place. `dbt system check` validates every
`data:` declaration without built apps.

**The deploy manifest owns what it sent.** `.dbt-deploy.json` records, for each file under
`share/<app>/`, the app it belongs to. Redeploying an app removes the files recorded for it that the
new deploy no longer produces, and `dbt system deploy` removes an app's recorded SD files when the
profile now puts its data in the sysbin (the SD copy would otherwise shadow the newer flash copy).
It never removes a file it did not record, nor another app's.

**Embedded assets are refused by a test.** A tracked C source under `apps/` or `sdk/` fails
`test_no_embedded_assets.py` for a string literal over 2048 bytes, a brace initializer of over 1024
integer or character literals, an `#include` of a non-source file, or `.incbin`; exceptions are
listed with a reason in `tools/dbt/embedded_assets_allow.yaml`.

## Consequences

- A card-less board ships data in its sysbin; a board with a card can keep it off flash.
- A file on the SD overrides the shipped one. For an `apps_sd` app the shipped copy and the override
  place are the same directory: a changed shipped file is overwritten on redeploy, a new name is
  never touched.
- FAT on the SD is case-insensitive and LittleFS in flash is case-sensitive: a data file must not
  depend on case.
- Data costs sysbin blocks on every card-less profile. A board that needs more raises
  `sysbin_size_kb` in `board.yaml` (a one-time reflash of the partition table).
- The old i2cscope folder on the card is not read any more; a user's own `.scn` there moves once by hand.

## Alternatives

- **Ask the kernel for the app's name** (a new export, an ABI bump): rejected, dbt already knows the
  manifest name at every compile.
- **SD whenever the board declares a slot:** rejected, `has_sd` defaults to true and the bench M5
  declares a slot with no card in it; a flash app has to work with no card.
- **A compatibility mode for the old `dst`:** rejected, the one in-tree user is migrated.
- **Writable state in the search order** (`/data/<app>/`): rejected, it has its own helpers and
  assets stay read-only.

## Addendum 2026-12-23: `/data/<daemon>/` overrides the daemon's Linux path

A daemon that has a Linux counterpart reads that daemon's path and format (`/etc/syslog.conf`, `/etc/ntp.conf`, `/etc/wpa_supplicant/wpa_supplicant.conf`, ...), and `/data/<daemon>/<file>` overrides it, so a person edits on the device what a re-flash does not erase. `duneos_conf_find(daemon, file, etc_path, out, outsz)` in libdune answers with `/data/<daemon>/<file>` when that is a regular file, else `etc_path`; the whole file wins, the two are never merged. `/etc/<app>/config.yaml`, with the same `/data/<app>/config.yaml` override, stays only for DuneOS's own apps that no Linux tool matches (`kb_iomatrix`). The comment on "Configuration paths" in `libdune.h` states the rule. `duneos_app_slot()` and `duneos_app_running()` find a daemon by name whatever the number of running apps, where the old fixed arrays of 8 and 16 slots could miss it.

## Addendum 2026-12-24: the companion's pending file

The companion tool keeps its state under `/data/companion/` (`/data/companion/pending`), the place of Linux's `/var/lib/fwupd`, and no longer at the root of the flash filesystem.
