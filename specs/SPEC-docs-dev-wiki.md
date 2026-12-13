Status: DELIVERED
Blocking questions: none
Files scope: mkdocs.yml, docs/**, .github/workflows/docs.yml, docs/requirements.txt (or tools/constraints.txt), README.md (badge/link only — no rewrite)
Priority: medium (public-launch prep — developer documentation)

# SPEC-docs — Developer wiki (MkDocs Material → GitHub Pages), DRAFT

## Context
Ahead of the public launch (end-Dec-2026/early-Jan-2027) DuneOS needs documentation at the level of its ambition. The wiki tooling decision is **MkDocs + Material theme, in-repo under `docs/`, published to GitHub Pages via CI**. This spec delivers the **developer track** (the priority) plus the scaffold and **stubs** for the user track. It is a **DRAFT for the user to review** — the orchestrator ships it as a draft PR; the user owns final tone/positioning (especially the landing page).

Source material to mine for ACCURATE content (cite real paths/APIs; do not invent): `CLAUDE.md` (architecture, boundaries, hard-won lessons), `docs/adr/*` (design intent, esp. ADR 001 error convention, 002-004 OSAL, 013 network, 016 captured-exit, 042 input intents, 043 ELF reader), `ROADMAP.md`, the kernel headers under `kernel/duneos_kernel/include/duneos/` (abi.h, driver_init.h, hal_*.h), `libdune/`, `sdk/`, `tools/dbt/`, `boards/*/board.yaml`, `apps/user/hello_world`. Current facts: ABI is **v5**; Phase 26 (OSAL) is **complete**; Phase 27 (networking) is **underway** (N1/N2). Do NOT hardcode a stale ABI number or phase status — read them from the tree.

## Scope
- **MkDocs scaffold**: `mkdocs.yml` (Material theme, nav tree, code highlighting, dark/light), a `docs/requirements.txt` pinning `mkdocs` + `mkdocs-material` (do not touch `tools/constraints.txt`), and `.github/workflows/docs.yml` that builds the site and deploys to GitHub Pages on push to `main` (use the standard `actions/configure-pages` + `actions/deploy-pages` flow; `mkdocs build --strict`).
- **docs/index.md** — a short, factual landing page (DRAFT; the user will rewrite the pitch). State what DuneOS is in plain terms + a nav to the two tracks.
- **Developer track** (`docs/dev/` — the focus, write these properly):
  1. `architecture.md` — the layer stack (apps → ABI → loader/VFS/supervisor → FreeRTOS → BSP), no-MMU model, ET_REL apps (`.dap`), flash-first VFS mounting at root, boot order.
  2. `kernel-userspace-boundary.md` — what lives in the kernel vs userspace; the ABI function table (not syscalls); permissions bitmask checked at load; drivers-as-libraries in userspace vs kernel drivers; captured vs spawned app execution (ADR 016, heap_size contract).
  3. `abi.md` — `abi.h`, the symbol table (`symbols.c`), `required_perm`, `DUNEOS_ABI_VERSION` and the loader's `required_abi_version >` rule, when to bump.
  4. `writing-an-app.md` — `duneos.yaml` manifest (arch, permissions, heap_size, icon, category), linking against `libdune.a` + the `sdk/` libs, the POSIX subset available, the captured-app contract (no pthread/free-what-you-malloc/close-what-you-open), build+deploy with `dbt` (`dbt build`, `dbt deploy`, `dbt info`). Use `apps/user/hello_world` as the worked example.
  5. `adding-a-driver.md` — kernel driver via `DUNEOS_DRIVER_REGISTER(prio, fn)` (`driver_init.h`), the Kconfig + CMake wiring, priorities; and the userspace-driver alternative (open `/dev/i2c-0` etc.).
  6. `adding-a-board.md` — `board.yaml` → `duneos-bspgen.py` → generated `board_config.h`/`sdkconfig.board`/`partitions.csv`/`idf_target.txt`; never hand-edit generated files; `.duneos_board` selection.
  7. `adding-an-architecture.md` — `arch/<arch>/arch.cmake` guard pattern, the HAL surface, reloc, the `tools/dbt/toolchain/<sdk>.py` plugin.
  8. `build-and-flash.md` — the `dbt` toolchain: build kernel, system image (sysbin + init.yaml), flash, monitor, the `dbt system` verbs, board/port selection files.
- **User track** (`docs/user/` — STUBS only, clearly marked "draft / to expand"): `what-is-duneos.md`, `flashing.md`, `running-apps.md`, `the-launcher.md`. One or two accurate paragraphs each + a TODO list; the user fleshes these out.
- **README**: add ONLY a one-line link/badge to the docs site — do NOT rewrite the README here.

## Acceptance criteria
- [ ] AC1 — `mkdocs build --strict` succeeds with no warnings (run it: `pip install -r docs/requirements.txt && mkdocs build --strict`). `--strict` fails on broken internal links, so every nav entry and cross-link must resolve.
- [ ] AC2 — `mkdocs.yml` declares the Material theme, a nav covering the index + all 8 dev pages + the 4 user stubs, and light/dark + code highlighting.
- [ ] AC3 — `.github/workflows/docs.yml` builds the site and deploys to GitHub Pages on push to main, using `mkdocs build --strict` and the official Pages actions; it is syntactically valid YAML (parse-check it).
- [ ] AC4 — Technical accuracy: the dev pages state ABI **read from abi.h at write time** (currently 5), Phase 26 complete / 27 underway, and every file path / API name cited exists in the tree (spot-check `DUNEOS_DRIVER_REGISTER`, `duneos.yaml` fields, `dbt` verbs, `arch.cmake` guard, bspgen outputs). No invented symbols or paths.
- [ ] AC5 — `docs/requirements.txt` pins mkdocs + mkdocs-material (and any plugin used); `tools/constraints.txt` is NOT modified.
- [ ] AC6 — The user-track pages exist as honest stubs (marked draft/TODO), not empty files; the dev-track pages are complete prose (not stubs).
- [ ] AC7 — No source/behaviour change: `git diff --stat` touches only docs/, mkdocs.yml, the docs workflow, and at most a one-line README link. No kernel/arch/app/tool code, no ABI change.

## Out of scope
- README rewrite / project positioning / taglines (user owns these).
- The full user-guide content (stubs only here).
- Screenshots / rendered images (can be added later).
- Changing `tools/constraints.txt` or the existing CI jobs.
- Auto-deploying to a custom domain.

## Risks
- `mkdocs build --strict` is unforgiving of broken links — keep cross-links relative and verified (AC1 catches this).
- Stale facts: ABI/phase numbers drift — read them from the tree, don't copy an old README number.
- GitHub Pages must be enabled on the repo (Settings → Pages → source = GitHub Actions) for the deploy to publish; the workflow is correct regardless, but note this as a one-time repo setting the user must flip (document it in the PR body, not a blocker for the build).
