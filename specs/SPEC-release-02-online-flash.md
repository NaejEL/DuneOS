Status: DELIVERED
Blocking questions: none
Files scope: .github/workflows/release.yml, .github/workflows/docs.yml, .github/workflows/ci.yml, tools/dbt/**, tools/dbt/tests/**, docs/**, mkdocs.yml, CHANGELOG.md, ROADMAP.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: SPEC-release-01-version-and-dbt-release
Priority: 3

# SPEC — RELEASE-02: tag-triggered release workflow, GitHub Release and a web flasher on Pages

## Context

RELEASE-01 (delivered, `specs/SPEC-release-01-version-and-dbt-release.md`) added `dbt release --profile <p> [--out] [--tag]` in `tools/dbt/release.py`. For each board it writes these files under `<out>/<board>/`:
- `duneos-<board>-v<version>.bin`: bootloader, partition table, app and sysbin, merged from 0x0 up to the end of sysbin (`merged_image()`).
- `manifest.json`: one ESP Web Tools build, with the image at offset 0 and `new_install_prompt_erase: true` (`web_tools_manifest()`).
- The catalogue `apps/*.dap`, `apps/index.json` and `apps/index.md`.
- `SHA256SUMS`.

`decide_tag()` refuses a `--tag` that differs from `v` + `DUNEOS_VERSION_STRING` (`abi.h`, currently `"0.5.0"`, ABI 5). It also refuses a version that has no `## [<version>]` heading in `CHANGELOG.md`. The version regex accepts only `\d+.\d+.\d+`, so a tag with a suffix (`-rc1`) can never pass. The two release profiles are `profiles/cardputer-release` (board `m5stack-cardputer`, 8 MB flash) and `profiles/t-embed-release` (board `lilygo-t-embed-cc1101`, 16 MB).

ROADMAP §6 item 8 still has four rows open: the web-flash page, publishing the catalogue, the tag-triggered workflow, and `docs/user/flashing.md`. The LEG-23 row waits for the first tag. The Route B paragraph says the workflow, the Release and the page "remain with RELEASE-02".

**Partition layout.** `tools/duneos-bspgen.py` `generate_partitions()` sets these offsets (`partitions.csv` is gitignored, so they come from the code):

| Region | Range | Notes |
| --- | --- | --- |
| bootloader | 0x0 | |
| partition table | 0x8000 | |
| `nvs` | 0x9000 to 0xF000 | |
| `phy_init` | 0xF000 | |
| `factory` | 0x10000 to 0x190000 | |
| `sysbin` | 0x190000 to 0x290000 | |
| `userdata` | 0x290000 to end of flash | mounted at `/data`, holds settings and WiFi `known.yaml` (`vfs.c:36,159`), `format_if_mount_failed` |

- The merged `.bin` stops at the end of sysbin, so it **never overlaps `/data`**.
- It does overwrite `nvs`/`phy_init` with 0xFF gap fill. The only NVS user in the tree is ESP-IDF's WiFi/PHY bring-up (`nvs_flash_init` in `drv_wifi.c:143` and `hal_wifi.c:78`). There is no `nvs_open`/`nvs_set` anywhere, so no DuneOS state lives there.
- Conclusion: an "update" can write **the same merged `.bin`** without a chip erase. No separate artefact is needed.

**Pages.** `.github/workflows/docs.yml` builds MkDocs (`mkdocs build --strict`) and deploys `site/` with `actions/deploy-pages`. It runs on a push to `main` (docs paths) and on `workflow_dispatch`. Every deployment replaces the whole site.
- ESP Web Tools fetches the manifest and the parts from the browser. GitHub Release asset URLs redirect without CORS headers, so the files must be served from Pages itself.
- The Pages `github-pages` environment allows deployments only from the default branch by default, so a tag-ref run cannot deploy there.
- A `GITHUB_TOKEN`-triggered `workflow_dispatch` *does* start a run (GitHub's documented exception).
- `releases/latest` excludes pre-releases.

**CI patterns to reuse** (`.github/workflows/ci.yml`):
- Kernels are built in `container: espressif/idf:v6.0.1` with `submodules: recursive`, by `echo $BOARD > .duneos_board` followed by `python tools/dbt.py flash kernel --build-only`.
- Matrices are derived from the tree (`tools/dbt/ci_matrix.py`, guarded by `test_ci_matrix.py`: no literal board or profile name in `ci.yml`).
- The host suite has a test-count `FLOOR` (1199).

**CardPuter USB.** On the CardPuter, DuneOS runs TinyUSB CDC (`console: none`), so Web Serial cannot auto-reset it into download mode. The user has to enter ROM download mode by hand (BOOT+RESET), or run `reboot download` from the shell (`docs/user/flashing.md`). The T-Embed console is USB-Serial-JTAG.

**CLAUDE.md lessons that apply:**
- Tests never invoke `tools/dbt.py`. They enter through `dbt.cli.main()` with `PYTHONPATH=tools`.
- Tests never read gitignored files. Regenerate the partition table in memory from the tracked `board.yaml`.
- Commit before measuring.
- Docs change in the same PR.

## Scope

1. **`.github/workflows/release.yml`**, on `push: tags: ['v*']` only. It runs four jobs in order:
   1. **check**: tag against version and changelog, with no build.
   2. **build**: matrix over the release profiles, derived from the tree. Each leg runs in the IDF container and runs `dbt release --tag ${{ github.ref_name }}` for one profile.
   3. **publish**: creates the GitHub Release, marked pre-release by the Q2 rule, with notes taken from the CHANGELOG section and the per-board assets.
   4. **pages**: runs `gh workflow run docs.yml --ref main`.
2. **Additions to `dbt release`** (pure functions, tested):
   - a second manifest, `manifest-update.json`;
   - `duneos-<board>-v<version>-apps.zip`, with root `apps/`, to unzip at the root of the SD card;
   - a guard that the merged image ends at or before the `userdata` offset;
   - the pre-release rule;
   - extraction of the release notes from `CHANGELOG.md`;
   - the release-asset naming and the Pages layout mapping;
   - a check-only tag mode used by the `check` job.
3. **`docs.yml`** gains a step between `mkdocs build --strict` and the artifact upload. It downloads the newest published release (pre-releases included, drafts excluded) and lays it out as `site/flash/<board>/{manifest.json, manifest-update.json, duneos-<board>-v<version>.bin, apps.zip, SHA256SUMS}`. If no release exists, it succeeds and writes nothing.
4. **Web flasher page** in the MkDocs nav (Chromium-only, Web Serial). For CardPuter and T-Embed it offers:
   - **Full install**: forced erase, with a warning that the device and `/data` are wiped.
   - **Update**: no erase, keeps `/data`.
   - A link to the catalogue zip, with SD instructions.
   - The CardPuter download-mode note.
   - The ABI note: after an update, replace the SD apps with the matching catalogue.

   It is online but not announced: no README banner.
5. Docs and housekeeping:
   - `docs/user/flashing.md` points to the page;
   - `docs/dev/release.md` describes the workflow;
   - `CHANGELOG.md`;
   - ROADMAP item 8, LEG-23, Route B and the pending board runs table;
   - CI `FLOOR`.

## Acceptance criteria

All pytest criteria run with `python -m pytest tools/dbt/tests -q` after commit, on fakes and tracked files only.

- [ ] AC1 — **Workflow trigger and permissions.** `tools/dbt/tests/test_release_workflow.py` parses `.github/workflows/release.yml` with PyYAML (it handles `on` being parsed as `True`) and asserts:
  - (a) the only trigger is `push.tags == ['v*']`;
  - (b) top-level `permissions` grants nothing beyond `contents: read`;
  - (c) only the publish job has `contents: write`;
  - (d) only the pages job has `actions: write`.
- [ ] AC2 — **Job graph.** The same test asserts:
  - (a) the build job `needs` the check job, publish `needs` build, and pages `needs` publish;
  - (b) the build job runs in `container: espressif/idf:v6.0.1`, checks out with `submodules: recursive`, and its matrix is a `fromJSON(...)` of a job output, with no literal profile or board name anywhere in `release.yml`;
  - (c) the build step passes `--tag ${{ github.ref_name }}` to `release`;
  - (d) the pages job runs `gh workflow run docs.yml --ref main`.
- [ ] AC3 — **Release profile derivation.** A pure function returns the release profiles of a profiles tree, as `(profile, board)` pairs.
  - On the real tree it returns exactly `cardputer-release` → `m5stack-cardputer` and `t-embed-release` → `lilygo-t-embed-cc1101`.
  - On a fake tree with two release profiles for the same board, it raises a named error.
- [ ] AC4 — **Tag check without a build.** `dbt.cli.main(["release", "--profile", "cardputer-release", "--tag", "v9.9.9", "--check-only"])` exits non-zero and names both `v9.9.9` and `v0.5.0`. The same call with `v0.5.0` exits 0. A fake `Steps` fails the test if any build step is called in either case. `release --help` lists `--check-only`.
- [ ] AC5 — **Release assets.** A pure naming function maps `(board, version)` to the flat release asset names:
  - `duneos-<board>-v<version>.bin`
  - `duneos-<board>-v<version>-manifest.json`
  - `duneos-<board>-v<version>-manifest-update.json`
  - `duneos-<board>-v<version>-apps.zip`
  - `duneos-<board>-v<version>-SHA256SUMS`

  A test checks that the names for the two release boards are pairwise distinct. The publish job uploads exactly these names for every derived board. This is verified by the workflow test, checking that the step uses the function's output or that the uploaded name pattern matches it.
- [ ] AC6 — **Pre-release rule.** `is_prerelease("0.5.0")` is True and `is_prerelease("1.0.0")` is False (major == 0 → pre-release; see Q2). The publish step passes `--prerelease` exactly when the function says so; the workflow test checks that the step's command calls it.
- [ ] AC7 — **Release notes.** A pure function extracts the body of `## [<version>]` from CHANGELOG text, stopping at the next `## [` heading.
  - On fake text it returns the exact section.
  - A missing heading raises a named error.
  - On the tracked `CHANGELOG.md` (read from the git index), the `0.5.0` section is non-empty and mentions the web flasher.
- [ ] AC8 — **Two manifests** (`test_release_manifest.py`, updated).
  - `manifest.json` (full install) sets `new_install_prompt_erase: false`: ESP Web Tools then erases on a new install without offering a choice.
  - `manifest-update.json` sets `new_install_prompt_erase: true`, so the user is offered the "Erase device" checkbox, which is unticked by default.
  - Both have:
    - the same `name` (the board is in it),
    - `version` = `DUNEOS_VERSION_STRING`,
    - one build with `chipFamily: "ESP32-S3"`,
    - `parts == [{"path": "duneos-<board>-v<version>.bin", "offset": 0}]`,
    - `new_install_improv_wait_time: 0` (DuneOS has no Improv).
  - `docs/dev/release.md` names the pinned esp-web-tools version and states which manifest key gives each behaviour. The board run confirms the behaviour.
- [ ] AC9 — **`/data` is never written by the image.** A pure function takes partition-table CSV text and an image length, and returns or raises: the image must end at or before the `userdata` offset.
  - (a) On tables regenerated **in memory** by `generate_partitions()` from the tracked `boards/m5stack-cardputer/board.yaml` and `boards/lilygo-t-embed-cc1101/board.yaml`, a length equal to the end of sysbin passes, and one byte more raises.
  - (b) A fake table with no `userdata` raises a named error.
  - (c) `run_release` calls it before writing either manifest. A fake run with an oversized image writes no manifest and exits non-zero.
- [ ] AC10 — **Catalogue zip.** On RELEASE-01's fake build tree (`test_release_image.py`/AC9 fixture), packaging also produces `duneos-<board>-v<version>-apps.zip` and `manifest-update.json`.
  - The zip's member list equals `apps/<name>.dap` for every catalogued app, plus `apps/index.json` and `apps/index.md`, with no other member and no absolute or `..` path.
  - Each member's bytes equal the file in `apps/`.
  - `SHA256SUMS` covers both new files and every line matches.
- [ ] AC11 — **Pages fetch.** These are pure functions, tested on fake GitHub API JSON:
  - (a) Release selection returns the newest non-draft release, pre-releases included, ordered by version. It returns None on an empty list.
  - (b) The layout function maps a release's assets to `flash/<board>/manifest.json`, `manifest-update.json`, `duneos-<board>-v<version>.bin`, `apps.zip` and `SHA256SUMS`, the inverse of AC5.
  - (c) A release that lacks any AC5 asset for a board raises an error naming the board and the asset.
  - (d) With no release, the entry point exits 0 and writes nothing.
- [ ] AC12 — **`docs.yml` wiring.** A test parses `docs.yml` and checks:
  - (a) the triggers are still `push` to `main` with the existing paths, plus `workflow_dispatch`;
  - (b) the build job has a step after `mkdocs build --strict` and before `upload-pages-artifact` that runs the AC11 entry point with `GH_TOKEN: ${{ github.token }}` and targets `site/`;
  - (c) the deploy job is unchanged (`deploy-pages`, environment `github-pages`).
- [ ] AC13 — **Flash page.** `docs/user/web-flash.md` exists and is in `mkdocs.yml` `nav:` under "User guide". A test reading the tracked file checks that it contains:
  - (a) one `<script type="module">` loading esp-web-tools pinned to an exact `X.Y.Z` version (no range or `latest`);
  - (b) four `<esp-web-install-button>` elements: full and update for each of `m5stack-cardputer` and `lilygo-t-embed-cc1101`. Their `manifest` attributes resolve, from the page's built location `site/user/web-flash/index.html` (`use_directory_urls`), to `site/flash/<board>/manifest.json` or `manifest-update.json`;
  - (c) a link per board to `flash/<board>/apps.zip`, resolving the same way;
  - (d) the strings "Chromium", "erases", "/data", "download mode" and "ABI".
  - `mkdocs build --strict` exits 0 (run by the `docs.yml` build job and locally with `pip install -r docs/requirements.txt`).
- [ ] AC14 — **No announcement.** `README.md` is not modified (`git diff --name-only origin/main...HEAD` lists no `README.md`), and `docs/index.md` has no banner or admonition about the web flasher.
- [ ] AC15 — **Docs and bookkeeping.** These are checked by reading the files:
  - `docs/user/flashing.md` links to `web-flash.md`, and the note "the web flasher … planned" is gone.
  - `docs/dev/release.md` describes:
    - the workflow and its jobs;
    - the pre-release rule;
    - the release assets;
    - the Pages fetch, including why it is not served from Release URLs;
    - full versus update and what each writes (0x0 up to the end of sysbin; `nvs`/`phy_init` reset; `userdata` untouched on update);
    - the "replace SD apps after an ABI change" rule;
    - how to re-run a failed release.
  - `CHANGELOG.md` records the workflow, the web flasher and the update manifest (Q11).
  - ROADMAP §6 item 8: the workflow, web-flash page, catalogue and `flashing.md` rows point to this spec as delivered with the board run open. The LEG-23 row says the first tag is pushed by the maintainer. The Route B paragraph no longer says "remain with RELEASE-02".
  - The "Pending board runs" table has a RELEASE-02 row (M + T).
- [ ] AC16 — **Gates.**
  - `python -m pytest tools/dbt/tests -q` is green after commit.
  - `FLOOR` in `.github/workflows/ci.yml` is raised by exactly the number of tests added, with a one-line comment in the existing style.
  - `test_ci_matrix.py` is still green.
  - No file under `kernel/`, `main/`, `arch/`, `apps/`, `profiles/` or `boards/` changes.

## Out of scope

- Pushing the `v0.5.0` tag and creating any release from this cycle: the maintainer pushes the tag after merge.
- Kernel, loader, `abi.h`, `DUNEOS_ABI_VERSION`, bspgen and its generated files, and the release profiles. The loader still accepts an older-ABI `.dap`. Handling this is documentation only, not a loader change.
- Improv Serial support, an M5Burner entry, Route A (SD-only boot).
- SD assets (icons, splash `.dr`) in the zip (Q13).
- Announcing the release: README banner, launch posts.
- Changing the Pages environment's protection rules in the repository settings.

## Risks

- **ESP Web Tools semantics:** the erase default, the checkbox default and `new_install_improv_wait_time` are taken from its documentation, not executed here. Pin an exact version; the board run is the proof.
- **Update writes `nvs`/`phy_init` as 0xFF:** this loses WiFi/PHY calibration data held by ESP-IDF, so the first boot after an update does a full calibration. No DuneOS state lives there today. A future `nvs_set` user would make an update lossy; `docs/dev/release.md` must say so.
- **Partition layout change between releases:** an update rewrites the partition table at the new offsets, and `/data` could then be misread or reformatted. Mitigation: a release that changes `generate_partitions()` constants says "full install required" in its CHANGELOG section (documented rule).
- **ABI bump on update:** kernel and sysbin always travel together in one image. But old SD `.dap` files still load (the loader rejects only `required_abi_version > DUNEOS_ABI_VERSION`). The page and docs tell users to replace `/sd/apps` with the matching zip.
- **CardPuter Web Serial:** the TinyUSB CDC port is not the ROM's, so the user must enter download mode by hand. A failed connect is the likely first-contact failure.
- **Pages deploy from a tag ref** is refused by the default `github-pages` environment rule. Hence `gh workflow run --ref main`. That run deploys `main`'s docs, which is intended.
- **Two docs runs racing** (a docs push during a release): `concurrency: pages` serialises them and both fetch the same newest release.
- **Re-running a failed release** after a partial upload (Q12).
- **CI lessons:** no `tools/dbt.py` in tests, no reading of gitignored `partitions.csv`/`idf_target.txt`, commit before measuring.
- **Docs size:** two 2.6 MB images plus zips per deployment, well within Pages limits.

## Board run (post-merge)

Owner policy: this spec merges on green CI. The verifier reports these criteria as **pending**, never failed. They are run after the maintainer pushes `v0.5.0`, from Chromium on the live Pages page, as a LEG-37 run on M and T: no stack-overflow or end-of-stack watchpoint report, no watchdog reboot.

1. **Full install** (M, then T): the erase happens without being offered as a choice, then the flash completes. The board boots to the launcher with `DuneOS 0.5.0 (ABI v5)` in klog, and `/data` is freshly formatted (`/data` listed in the mounts). On M, download mode is entered as the page instructs.
2. **Catalogue:** unzip `apps.zip` at the SD root. The catalogue apps appear in the launcher next to the flash apps and one of them runs.
3. **Update** (M, then T): first save a WiFi network in `settings`/`wifi` (writes `known.yaml` under `/data`) and change one setting. Run "Update" with "Erase device" left unticked. After reboot:
   - the network and the setting are still there;
   - klog shows no `/data mount failed` and no reformat;
   - the launcher and the SD apps still work.
4. The GitHub Release for `v0.5.0` is marked pre-release and carries exactly the AC5 assets for both boards. Its notes equal the CHANGELOG `0.5.0` section.

## Open questions

- Q1 — What does the workflow publish, and when?
  Answer: on a `v*` tag, build `dbt release` for `cardputer-release` and `t-embed-release`. Publish a GitHub Release with the merged `.bin`, the ESP Web Tools manifest(s) and one catalogue zip per board (owner, 2026-12-13).
- Q2 — Which releases are pre-releases?
  Answer: v0.5.0 is a pre-release (owner). Rule chosen: pre-release iff major == 0. A `-rc` suffix rule is useless here because `DUNEOS_VERSION_STRING` only matches `\d+.\d+.\d+`, so a suffixed tag fails the version check anyway. SemVer §4 makes 0.y.z "anything may change", which is the honest label until 1.0.
- Q3 — How is the version consistency checked?
  Answer: the tag must equal `v` + `DUNEOS_VERSION_STRING`, else fail (owner). This is enforced in the `check` job before any build, and again by `dbt release --tag`.
- Q4 — What does the flash page look like, and is it announced?
  Answer: a page on the existing MkDocs Pages site using ESP Web Tools, Chromium only, offering CardPuter and T-Embed. It is online but not announced (owner).
- Q5 — Which install modes are offered?
  Answer: both, full (erase) and update (keeps `/data`) (owner). Investigation result: the merged `.bin` ends at the sysbin end (0x290000), before `userdata`, so the update reuses the same `.bin` through `manifest-update.json` without erase. No separate artefact is needed.
- Q6 — How does the page get the artefacts?
  Answer: specified here. `docs.yml` downloads the newest release (pre-releases included) into `site/flash/` at every deploy. The release workflow triggers `docs.yml` on `main` through `workflow_dispatch`. Committing binaries to the repository is rejected (history bloat). Deploying Pages from the tag run is rejected (environment rule).
- Q7 — Who pushes the tag?
  Answer: the maintainer, after merge. The cycle never tags (owner).
- Q8 — When does the hardware run happen?
  Answer: post-merge on M and T. The spec merges on green CI and the verifier reports the hardware criteria as pending (owner).
- Q9 — Is the build matrix a literal list or derived from the tree?
  Default: derived (profiles named `*-release`, one per board), as LEG-10 does for `ci.yml`.
  Answer: derived (profiles named `*-release`, one per board), as LEG-10 does for `ci.yml`. (default applied automatically)
- Q10 — How is esp-web-tools loaded?
  Default: from a CDN, pinned to an exact version in the page. Vendoring the script is not needed for an unannounced page.
  Answer: from a CDN, pinned to an exact version in the page. Vendoring the script is not needed for an unannounced page. (default applied automatically)
- Q11 — Where does the CHANGELOG entry go?
  Default: `0.5.0` has never been tagged, so the current `Unreleased` items and RELEASE-02's go under `## [0.5.0]`, with an empty `## [Unreleased]` above it. That way the v0.5.0 notes (AC7) describe what it ships.
  Answer: `0.5.0` has never been tagged, so the current `Unreleased` items and RELEASE-02's go under `## [0.5.0]`, with an empty `## [Unreleased]` above it. That way the v0.5.0 notes (AC7) describe what it ships. (default applied automatically)
- Q12 — What happens when the release workflow is re-run on an existing release?
  Default: the publish job creates the release if absent, otherwise re-uploads the assets with overwrite. It never deletes a release.
  Answer: the publish job creates the release if absent, otherwise re-uploads the assets with overwrite. It never deletes a release. (default applied automatically)
- Q13 — Does the zip carry SD assets (icons, splash logo)?
  Default: no. The launcher falls back to initials and the procedural splash (ASSETS-01); adding them later is additive.
  Answer: no. The launcher falls back to initials and the procedural splash (ASSETS-01); adding them later is additive. (default applied automatically)
- Q14 — What does the page show before any release exists?
  Default: static text under the buttons says the flasher works once a release is published, with a link to the Releases page. No client-side detection.
  Answer: static text under the buttons says the flasher works once a release is published, with a link to the Releases page. No client-side detection. (default applied automatically)
- Q15 — What is the page's path and nav title?
  Default: `docs/user/web-flash.md`, nav "User guide → Flash from your browser".
  Answer: `docs/user/web-flash.md`, nav "User guide → Flash from your browser". (default applied automatically)

- [ ] MANUAL (post-merge) — after the maintainer pushes `v0.5.0`, the GitHub Release exists as a pre-release with the AC5 assets, the Pages flash page serves both boards, and the board run above passes on M and T.
