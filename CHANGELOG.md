# Changelog

All notable changes to DuneOS are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The minor number of a
version equals `DUNEOS_ABI_VERSION`; the patch number counts releases with no ABI
change ([release process](docs/dev/release.md)).

## [Unreleased]

### Fixed

- `dbt flash kernel` and `dbt system flash` resolve the serial port the same way,
  once per command: a stale `.duneos_port` (the ACM number changes after
  `reboot download`) is replaced by the attached ROM download device, which gets
  the no-reset flags on every esptool call; a board still running DuneOS is told
  to `reboot download`; two candidates are refused. `flash kernel` gains `--port`.

## [0.5.0]

First versioned baseline: kernel ABI 5.

### Added

- `dbt release --profile <p>`: merged flash image, ESP Web Tools `manifest.json`
  (full install, erases) and `manifest-update.json` (update, keeps `/data`), `.dap`
  catalogue (`apps/index.json`, `apps/index.md`), `apps.zip` to unzip at the SD
  root, and `SHA256SUMS` for one board. `--check-only` checks the tag without
  building.
- Tag-triggered release workflow (`.github/workflows/release.yml`): a `v*` tag
  builds both release profiles and publishes a GitHub Release, a pre-release
  while the major version is 0.
- Web flasher on the documentation site ("Flash from your browser", Chromium
  only), full install or update, fed by the newest release at every docs deploy.
- `cardputer-release` and `t-embed-release` profiles: flash-minimal images.
- Optional `description` field in `duneos.yaml` (dbt-only, not embedded in the
  binary); every catalogued app carries one.

- ET_REL loader for `.dap` applications, per-app permissions and heap pools.
- Declarative boards (`board.yaml` → generated C header and Kconfig fragment).
- Boards: M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC and others.
- `dbt` build tool: apps, system images from profiles, QEMU smoke bench.
- SDK: graphics, input intents, UI toolkit, sensors, audio, radio and NFC drivers.
