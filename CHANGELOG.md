# Changelog

All notable changes to DuneOS are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The minor number of a
version equals `DUNEOS_ABI_VERSION`; the patch number counts releases with no ABI
change ([release process](docs/dev/release.md)).

## [Unreleased]

### Added

- `dbt release --profile <p>`: merged flash image, ESP Web Tools `manifest.json`,
  `.dap` catalogue (`apps/index.json`, `apps/index.md`) and `SHA256SUMS` for one
  board.
- `cardputer-release` and `t-embed-release` profiles: flash-minimal images.
- Optional `description` field in `duneos.yaml` (dbt-only, not embedded in the
  binary); every catalogued app carries one.

## [0.5.0]

First versioned baseline: kernel ABI 5.

### Added

- ET_REL loader for `.dap` applications, per-app permissions and heap pools.
- Declarative boards (`board.yaml` → generated C header and Kconfig fragment).
- Boards: M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC and others.
- `dbt` build tool: apps, system images from profiles, QEMU smoke bench.
- SDK: graphics, input intents, UI toolkit, sensors, audio, radio and NFC drivers.
