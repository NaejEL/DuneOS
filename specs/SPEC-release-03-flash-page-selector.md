Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/release_pages.py, tools/dbt/release.py, tools/dbt/release_ci.py, tools/dbt/tests/**, docs/user/web-flash.md, docs/user/flashing.md, docs/javascripts/**, docs/stylesheets/**, docs/assets/flash/**, mkdocs.yml, .github/workflows/docs.yml, .github/workflows/release.yml, .github/workflows/ci.yml, docs/dev/release.md, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — RELEASE-03: one compact flash page with board / version / mode selectors

## Context

v0.5.0 put the web flasher online (RELEASE-02): https://naejel.github.io/DuneOS/user/web-flash/. The owner's review:
- The page is broken in places. It still shows a "No release yet?" note.
- It is too verbose.
- It cannot scale. It has one chapter per board with hard-coded buttons (`docs/user/web-flash.md`), and `tools/dbt/release_pages.py` lays out **only the newest release** under `site/flash/<board>/`. With 10 boards and 20 versions it would be unreadable, and older versions are not flashable at all.

The owner wants a single compact form with drop-down menus: board, version (only 0.5.0 today), and install mode, then one install button.

The **serial port** cannot be a drop-down. The Web Serial API only exposes a port the user picks in the browser's own chooser, which opens when the install button is pressed. The page says so in one line next to the button.

## Scope

### Data: every release, and an index

- `release_pages.py` lays out **every** published release, not only the newest:
  - files go under `site/flash/<version>/<board>/`, holding `manifest.json`, `manifest-update.json`, the merged `.bin`, `apps.zip` and `SHA256SUMS`;
  - each manifest's relative `path` keeps working from its own directory.
- It also writes `site/flash/index.json`, generated, never hand-written:
  - boards: id, display name, one-line note (for example the CardPuter's download-mode tip), chip family;
  - versions: newest first, with tag, date, whether it is a pre-release, and the release URL;
  - for each (version, board) pair that exists: the two manifest URLs and the `apps.zip` URL.

  Board display names and notes come from the repo (`boards/<board>/board.yaml` if it has a display name, else one small mapping in `release_pages.py`), not from page markup.
- Keep the current `site/flash/<board>/…` paths as aliases of the newest release, so links already shared keep working.
- With no release published, it writes an index with empty lists and succeeds, as today.

### Page

`docs/user/web-flash.md` becomes short: one paragraph of intro, the form, and a collapsed "Help" section (`??? note`).

The form, driven by a small script under `docs/javascripts/` that reads `flash/index.json`:
- **Board**: a select listing the boards in the index. The selected board's one-line note is shown under it.
- **Version**: a select, newest first; a pre-release is labelled "(pre-release)". The list only offers versions that exist for the chosen board.
- **Mode**: "Full install (erases the board)" or "Update (keeps /data)". The consequence of each mode is shown in one line, no table.
- **One** `<esp-web-install-button>`. Its `manifest` attribute is set from the three choices. Keep the ESP Web Tools version pinned, as today.
- **Links** for the chosen pair: the release notes, `apps.zip` (with the line "unzip at the SD card root"), and `SHA256SUMS`.
- **Fallback**: when JavaScript is off or the browser has no Web Serial support, the button area says which browsers work and links the Releases page. ESP Web Tools already renders its own unsupported message, so reuse it.

The "Help" section holds, briefly:
- browser support;
- what full install and update each do to `/data`, `nvs` and `phy_init`;
- the CardPuter download-mode steps;
- what to do if the port does not appear.

These facts come from today's page and `docs/dev/release.md`; do not invent new hardware facts. Remove the "No release yet?" note: the form shows "No release published yet" when the index is empty.

No version or board name may be hard-coded in the page or the script. A new board or a new release appears without any edit to the docs.

### Tests

pytest for `release_pages.py`, with fake `gh` data and no network:
- several releases, pre-releases among them, and boards missing from some releases;
- layout paths, `index.json` contents and order, and the aliases of the newest release;
- the no-release case;
- every manifest path resolves inside the laid-out tree.

A static check that `web-flash.md` and the script contain no literal version string (such as `0.5.0`) and no board id.

## Acceptance criteria

1. The tests are green; `python3 tools/dbt.py test` is green; the CI floor is raised by the tests added.
2. `mkdocs build --strict` passes. CI's docs job is the gate if mkdocs cannot run locally.
3. Running `release_pages` locally into a scratch `site/` against the real repo (`gh release list`) produces `flash/0.5.0/<board>/…` for both boards, `flash/index.json` and the aliases. Attach the index to the PR.
4. `docs/dev/release.md` describes the layout and the index in one short paragraph.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — On the live page in Chrome:
  - pick each board, 0.5.0 and each mode, and check the button loads the expected manifest (network tab);
  - flash one board end to end with Update and confirm `/data` is kept;
  - flash it with Full install and confirm the board boots.

## Out of scope

- Hosting binaries anywhere but Pages. Release asset URLs send no CORS headers, which is why the files are copied to Pages today.
- Per-app selection inside the flasher.

## Risks

- Pages size grows with every release. Each version × board is about 3 MB plus its `apps.zip`. Report the size of the laid-out tree in the PR. If it nears the Pages limit, leave a cap or pruning rule as a ROADMAP note, not as part of this spec.

## Open questions

- none

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Run tests only through `python3 tools/dbt.py …`.
