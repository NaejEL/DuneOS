# Releasing

A release is one tag, one changelog entry and, per board, a set of files built by
`dbt release`. This page is the process, the workflow that runs it on a tag and
the web flasher that serves the result.

## The version

`DUNEOS_VERSION_STRING` in
`kernel/duneos_kernel/include/duneos/abi.h` is the **only** place the version is
written. `dbt release`, the ESP Web Tools manifests and the catalogue index read it
from there; nothing else copies it.

The version is `MAJOR.MINOR.PATCH` and follows the ABI:

- the **minor** number equals `DUNEOS_ABI_VERSION` (ABI 5 gives `0.5.x`);
- the **patch** number counts releases with no ABI change.

A test fails when the minor number and `DUNEOS_ABI_VERSION` disagree, so an ABI
bump without a version bump is caught before it is released. Bumping the ABI is
covered in [The ABI](abi.md).

## Cutting a tag

The tag is `v` followed by the version string. To release:

1. Bump `DUNEOS_VERSION_STRING` in `abi.h` if the ABI changed (patch otherwise).
2. In `CHANGELOG.md`, rename `## [Unreleased]` to `## [<version>]` and open a new
   empty `## [Unreleased]` above it.
3. Merge, then tag the merge commit `v<version>` and push the tag. The maintainer
   pushes it; pushing it starts the [release workflow](#the-release-workflow).

`dbt release` refuses to run — before it builds anything — when `--tag` differs
from `v<version>` or when `CHANGELOG.md` has no `## [<version>]` heading.
`dbt release --profile <p> --tag v<version> --check-only` runs those checks and
stops. A tag with a suffix (`-rc1`) can never pass: the version is
`MAJOR.MINOR.PATCH` only.

## `dbt release`

```bash
python tools/dbt.py release --profile cardputer-release   # with the CardPuter active
python tools/dbt.py release --profile t-embed-release     # with the T-Embed active
```

| Flag | Meaning |
| --- | --- |
| `--profile` | the release profile (required, one per run) |
| `--out` | output directory, default `build/release` |
| `--tag` | expected tag; must equal `v<version>` |
| `--check-only` | check the tag, the version rule and the CHANGELOG heading, then stop; nothing is built |

The profile's board must be the active board (`.duneos_board`), as with
`dbt qemu`: `sdkconfig` is board-specific, and `dbt release` never rewrites the
file. It builds the kernel, the profile's apps and its `sysbin` image, then writes
under `<out>/<board>/`:

| File | Contents |
| --- | --- |
| `duneos-<board>-v<version>.bin` | bootloader, partition table, kernel and `sysbin`, merged from offset 0 up to the end of `sysbin` |
| `duneos-<board>-v<version>.elf` | the kernel with its symbols: what turns an address of a crash log into a line, `xtensa-esp32s3-elf-addr2line -pfie <elf> <address>` (`riscv32-esp-elf-addr2line` on an ESP32-P4) |
| `manifest.json` | the [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifest for a **full install**: one build, the image at offset 0, `new_install_prompt_erase: false` |
| `manifest-update.json` | the same build for an **update**: `new_install_prompt_erase: true` |
| `apps/<name>.dap` | every user app built for this board that is not in the profile's flash image (no `test_*`, no `qemu_*`) |
| `apps/index.json`, `apps/index.md` | the catalogue: name, version, description, category, ABI, arch, board, requires, file, size, SHA-256 |
| `duneos-<board>-v<version>-sd.zip` | the SD tree, members at the root of the card: `apps/*` (the `.dap` files and the two index files), `share/icons/*.dr` and `etc/**` (the board's art, PNGs converted to `.dr` on the PC, never a PNG). Built by `flashimg.stage_sd_tree`, the function `dbt system deploy` also uses |
| `SHA256SUMS` | the SHA-256 of every file above |

Both manifests set `new_install_improv_wait_time: 0` (DuneOS has no Improv). The
web page pins ESP Web Tools **10.0.1**; the keys behave as that version's
documentation says: with
`new_install_prompt_erase: false` it erases on a new install without offering a
choice, with `true` it offers an "Erase device" checkbox, unticked by default.

The release profiles are flash-minimal (see
[System images & profiles](dbt/system-images.md)); everything else is a `.dap`
to copy onto an SD card. A `.dap` is built per board, so the catalogue is split by
board.

`<out>/<board>/` is replaced on every run, but only when `<out>` carries the
`.dbt-release` marker that `dbt release` writes there; any other existing
directory is refused rather than deleted.

### The `description` field

A catalogued app declares `description` in its `duneos.yaml`: a string of at most
120 characters (`DESCRIPTION_MAX_LEN` in `tools/dbt/manifest.py`). It is optional
for the loader, dbt-only (dropped before the manifest is embedded in the `.dap`),
and is what `apps/index.json` and `apps/index.md` show. Every app a release
profile catalogues must have one.

### CI coverage

The CI build matrix elects the profile with the most flash apps per board, so on
the T-Embed it now packs `t-embed-release` instead of `t-embed-default`.

## Flashing the merged image

The merged image already contains the partition table, so it is written at
offset 0. Erase first on a board that held something else:

```bash
esptool --chip esp32s3 erase_flash
esptool --chip esp32s3 write_flash 0x0 duneos-<board>-v<version>.bin
```

The image stops at the end of `sysbin`; the `userdata` partition behind it is
formatted on first boot. `dbt release` refuses to write a manifest when the
image would end past the `userdata` offset of the board's partition table.

## The release workflow

`.github/workflows/release.yml` runs on a `v*` tag push and nothing else. Four
jobs, in order, each needing the one before:

1. **check**: the tag must equal `v<version>` and the version needs its CHANGELOG
   heading (`python -m dbt.release_ci check`, no build). It also derives the build
   matrix from `profiles/*-release`, one profile per board: a second release
   profile for a board is an error, and no profile or board name is written in the
   workflow.
2. **build**: one leg per release profile, in the `espressif/idf:v6.1.1`
   container, running `dbt release --tag <tag>`; the board's files are uploaded as
   the artefact `release-<board>`.
3. **publish**: creates the GitHub Release, or, when it already exists,
   re-uploads the assets over the old ones. It never deletes a release. Notes are
   the CHANGELOG section of the version.
4. **pages**: runs `gh workflow run docs.yml --ref main`.

Only **publish** holds `contents: write` and only **pages** holds `actions: write`.

### Pre-release rule

A release is marked **pre-release** exactly when the major version is 0
(`is_prerelease` in `tools/dbt/release.py`): SemVer makes `0.y.z` "anything may
change", which is the honest label until 1.0. `releases/latest` ignores
pre-releases.

### Release assets

Per board, flat names (`release_asset_names`):

| Asset | What it is |
| --- | --- |
| `duneos-<board>-v<version>.bin` | the merged image |
| `duneos-<board>-v<version>.elf` | the kernel with its symbols, not copied to the web page |
| `duneos-<board>-v<version>-manifest.json` | full-install manifest |
| `duneos-<board>-v<version>-manifest-update.json` | update manifest |
| `duneos-<board>-v<version>-sd.zip` | the SD tree: apps, icons, splash logo |
| `duneos-<board>-v<version>-SHA256SUMS` | digests of the files in the `dbt release` output |

`SHA256SUMS` lists the names `dbt release` wrote (`manifest.json`,
`manifest-update.json`, `...-sd.zip`), not the prefixed release names. The
manifests' `parts[].path` is the bare image name, so they only work next to the
image: the copy on Pages is laid out that way.

### Pages and the web flasher

`docs.yml` downloads every published release (pre-releases included, drafts
excluded) at every deploy and lays each out as `site/flash/<version>/<board>/` with
`manifest.json`, `manifest-update.json`, the image, `sd.zip` and `SHA256SUMS`
(`tools/dbt/release_pages.py`). It also writes the generated `site/flash/index.json`
(boards with display name, note and chip; versions newest first with date,
pre-release flag, release URL and per-board file paths), which the form on the page
reads, and keeps `site/flash/<board>/` as a copy of the newest release so old links
work. A board absent from a release is simply not offered for it. With no release it
writes an empty index and succeeds. Board display names and notes live in
`BOARD_INFO` in `release_pages.py`; the page and its script name no version or board.

The files are served from Pages, not from the Release URLs, because ESP Web Tools
fetches them from the browser and GitHub's Release asset URLs redirect without
CORS headers. The release workflow cannot deploy Pages itself: the `github-pages`
environment only accepts the default branch, so the tag run asks `docs.yml` to run
on `main` instead. Two docs runs racing are serialised by `concurrency: pages`
and both read the same newest release.

The page is [Flash from your browser](../user/web-flash.md). It is online but not
announced: nothing in the README or the home page points at it.

### Full install and update

Both write the same image: from offset 0 up to the end of `sysbin`
(`0x290000` on the current layout).

| | Full install | Update |
| --- | --- | --- |
| Manifest | `manifest.json` | `manifest-update.json` |
| Erase | forced, before writing | an "Erase device" checkbox, unticked |
| `nvs`, `phy_init` | rewritten (0xFF) | rewritten (0xFF) |
| `userdata` (`/data`) | erased | never written, kept |

An update resets `nvs` and `phy_init`, so the first boot calibrates the radio
again. No DuneOS state lives there today (only ESP-IDF's WiFi/PHY bring-up uses
NVS); a future `nvs_set` user would make an update lossy, and this table must
change with it. A release that changes the partition layout
(`generate_partitions()` in `tools/duneos-bspgen.py`) must say **full install
required** in its CHANGELOG section.

### After an ABI change

Kernel and `sysbin` always travel in one image, but the loader still accepts an
older-ABI `.dap`. After any update, replace `/sd/apps` with the `sd.zip` of the
same release.

### Re-running a failed release

Re-run the failed jobs of the workflow run. **publish** uploads over the existing
assets, so a partial upload is repaired. To redeploy only the site, run the
`Docs` workflow by hand on `main`.
