Status: APPROVED (owner, 2026-12-17) — "chercher des gains dans le SDK, oui"
Blocking questions: none
Files scope: sdk/**, libdune/src/**, lib/st7789/**, tools/dbt/constants.py, tools/dbt/tests/**, tests/host/**, docs/adr/022-app-elf-section-optimization.md, docs/dev/sdk/graphics.md, .github/workflows/ci.yml, project/legacy-audit.md, ROADMAP.md, CHANGELOG.md
Depends on: RAM-GC-01
Delivered when: the LEG-37 board run (below) passes on the CardPuter and the T-Embed (every app's bytes change).

# SPEC - SDK-SLIM-01: fewer resident bytes in the SDK every app links

## Problem

Apps are statically linked, so a byte saved in an SDK function is saved in every app that uses it. On the
CardPuter (no PSRAM) the 61440 B exec pool holds every app's code. Settings needed 20860 B beside the launcher
and WiFi, against a largest free extent of 20312 B. Owner decisions: no shared SDK library, no kernel export of SDK
code, no XIP, `-Os` stays.

## Decision

Behaviour-preserving size work only, highest total (bytes x apps) first, each change kept only when measured:
tables for ladders, one helper for two copies, glyph drawing through `gfx_blit`, `gfx_open_mode(GFX_MODE_STREAM)`
inline so a streaming app links no buffer set-up, and three Xtensa flags (`-mno-target-align`, `-fno-jump-tables`,
`-fno-tree-sra`). No public signature or visible behaviour changes. Tests pinning the behaviour were committed
before each restructuring (`test_find_key_edges`, `test_every_key_code_against_the_reference`,
`test_every_label_against_the_reference`, `test_ui_statusbar`).

## Acceptance criteria

1. Host suites stay green; the pinning tests above pass against the code before and after the change.
2. `cardputer-full` exec bytes of all apps: 322216 -> 304840 B (-17376 B, -5.4%); boot set (S1) 39056 -> 37508 B.
3. Launcher 19680 -> 18248 B, settings 20860 -> 19992 B (below the 20312 B extent: it starts beside launcher + WiFi).
4. Every dbt post-link gate (TLS, imports, relocation types) passes; only `R_XTENSA_32` and `R_XTENSA_SLOT0_OP` remain.
5. `dbt system size` passes for the six profiles; the CI pytest floor rises by the two tests added.

## LEG-37 board run

Both boards: three cold boots to the launcher, no end-of-stack report or watchdog reboot; launcher, settings (beside
launcher + WiFi on the CardPuter), files, snake, tetris, waves, wifi, gfx_demo, i2cscope; battery cell, wallpaper
and status bar unchanged to the eye; rotary and keyboard navigation on the T-Embed and the CardPuter.
