Status: PROPOSED
Blocking questions: none
Files scope: tools/dbt/release.py, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/release_pages.py, tools/dbt/tests/**, docs/dev/**, docs/user/**, docs/javascripts/**, README.md, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — RELEASE-04: the release zip carries everything the SD card needs

## Context

A user who flashes from the web page and unzips `duneos-<board>-<version>-apps.zip` onto the SD card gets the procedural splash mark instead of the DuneOS logo, and no per-app icons. Since ASSETS-01 those files live on the SD card:
- `/sd/etc/splash/logo.dr`;
- `/sd/share/icons/<app>.dr`.

Only `dbt system deploy` writes them (`flashimg.py`). The release zip (`release.py` `apps_zip()`) holds only `apps/*.dap`, so a release user can never get the logo or the per-app icons.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- **One SD tree, two consumers.** The SD content `dbt system deploy` writes (apps, `share/icons/*.dr`, `etc/**` with PNGs converted to `.dr`, and whatever else it stages) is produced by **one** function. Both `system deploy` and `dbt release` call it: deploy writes it to the card, release zips it. Do not keep two lists of what goes on the SD card.
- **Writes to the SD card are staged, then copied.** Stage the whole tree in a temporary directory first, including the PNG→`.dr` conversion, then copy it to the card. Do not convert in place on the card.
  - Today `_convert_etc_pngs` converts on the card itself and then `unlink()`s the PNG. A card that drops off mid-deploy crashed it with a `FileNotFoundError` traceback.
  - A failed copy reports which file failed and exits non-zero, with no traceback.
- **The zip is renamed.** It becomes `duneos-<board>-<version>-sd.zip`, with members at the root of the SD card (`apps/…`, `share/icons/…`, `etc/splash/logo.dr`, …). Update the manifests, `flash/index.json`, the flash page links and the user docs that name the old file.
- **The web flash page and `docs/user`** say in one line: unzip the SD zip at the root of the card to get the apps, the icons and the splash logo.
- **Tests (pytest, regenerated into `tmp_path`):**
  - the release zip for each released board contains `etc/splash/logo.dr` and the `share/icons/*.dr` that `system deploy` stages for the same profile, the same set of paths;
  - a deploy to a destination that disappears mid-copy exits non-zero without a traceback.

## Acceptance criteria

1. For each board `dbt release` builds, the SD zip's member list equals the tree `dbt system deploy` would write for the same profile.
2. `etc/splash/logo.dr` is in the zip of every board whose `boards/<board>/etc/splash/logo.png` exists.
3. No `.png` from `etc/` reaches the card or the zip; only the converted `.dr` does.
4. `system deploy` never converts or deletes files on the destination card.
5. The flash page and the user docs link the new `-sd.zip`, and no tracked doc names `-apps.zip` any more.
6. `python3 tools/dbt.py test` passes.

Delivered when: merged on main.
