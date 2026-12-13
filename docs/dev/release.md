# Releasing

A release is one tag, one changelog entry and, per board, a set of files built by
`dbt release`. This page is the process; the CI workflow that runs it on a tag and
publishes the result is a follow-up (RELEASE-02).

## The version

`DUNEOS_VERSION_STRING` in
`kernel/duneos_kernel/include/duneos/abi.h` is the **only** place the version is
written. `dbt release`, the ESP Web Tools manifest and the catalogue index read it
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
3. Merge, then tag the merge commit `v<version>`.

`dbt release` refuses to run — before it builds anything — when `--tag` differs
from `v<version>` or when `CHANGELOG.md` has no `## [<version>]` heading.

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

The profile's board must be the active board (`.duneos_board`), as with
`dbt qemu`: `sdkconfig` is board-specific, and `dbt release` never rewrites the
file. It builds the kernel, the profile's apps and its `sysbin` image, then writes
under `<out>/<board>/`:

| File | Contents |
| --- | --- |
| `duneos-<board>-v<version>.bin` | bootloader, partition table, kernel and `sysbin`, merged from offset 0 up to the end of `sysbin` |
| `manifest.json` | the [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifest: one build, the image at offset 0, an erase prompt on new installs |
| `apps/<name>.dap` | every user app built for this board that is not in the profile's flash image (no `test_*`, no `qemu_*`) |
| `apps/index.json`, `apps/index.md` | the catalogue: name, version, description, category, ABI, arch, board, requires, file, size, SHA-256 |
| `SHA256SUMS` | the SHA-256 of every file above |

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
formatted on first boot.
