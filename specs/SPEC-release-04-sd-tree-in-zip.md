Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/release.py, tools/dbt/cli.py, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/release_pages.py, tools/dbt/tests/**, docs/dev/**, docs/user/**, docs/javascripts/**, README.md, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 2

# SPEC — RELEASE-04: the release ships the SD tree, and image conversion happens on the PC

## Context

A user who flashes from the web page and unzips `duneos-<board>-<version>-apps.zip` onto the SD card gets the procedural splash mark instead of the DuneOS logo. Since ASSETS-01, `/sd/etc/splash/logo.dr` lives on the SD card, and only `dbt system deploy` writes it (`flashimg.py`). The release zip (`release.py` `apps_zip()`) holds only `apps/*.dap`.

On 2026-12-14, `system deploy` to a card that dropped off mid-copy crashed with a `FileNotFoundError` traceback:
- `_convert_etc_pngs` converts on the card itself;
- it then `unlink()`s the PNG.

ICONS-02 will add `share/icons/<theme>/<size>/` to the SD tree. This spec owns the tree's single producer, so ICONS-02 only adds content to it.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`. Never run `git restore`, `git checkout --`, `git reset` or `git rm`.

## Scope

1. **One function produces the SD tree in a staging directory:** apps, `etc/**` (PNGs converted to `.dr`, never the PNG itself), and today's `share/icons/*.dr`. `system deploy` copies that tree to the card, and `dbt release` zips it.
2. **The PNG→`.dr` conversion of `etc/**` happens on the PC, in the staging directory, before the copy** — no longer on the card (`_convert_etc_pngs` today converts on the card then `unlink()`s the PNG there). This is the only change to what `deploy` does on the card: it keeps writing, replacing and removing files there as it does today. A failed copy names the file and exits non-zero, with no traceback.
3. **The zip** becomes `duneos-<board>-<version>-sd.zip`, with members at the root of the card. Update the manifests, `flash/index.json`, the flash-page links and the user docs (one line: unzip at the root of the card for the apps, the icons and the splash logo).

## Acceptance criteria

1. For each released board, the SD zip's member list equals the staged tree of `system deploy` for the same profile. `apps/` is the caller's input to the one staging function (deploy stages the profile's `apps_sd`, the release the catalogue), so the comparison is outside `apps/`.
2. `etc/splash/logo.dr` is in the zip of every board with `boards/<board>/etc/splash/logo.png`, and no `.png` from `etc/` is.
3. A deploy to a destination removed mid-copy (simulated in `tmp_path`) exits non-zero, names the file, and prints no traceback; no `.png` from `etc/` is ever written to the destination.
4. No tracked doc names `-apps.zip`, and `python3 tools/dbt.py test` is green.

Delivered when: merged on green CI.
