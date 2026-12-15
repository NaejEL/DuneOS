Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/hal_wifi.h, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/arch.cmake, ROADMAP.md, specs/SPEC-net-n1-hal-wifi-seam.md, .github/workflows/ci.yml
Depends on: 
Priority: 2

# SPEC — net-n1-hal-wifi-seam: WiFi control-plane HAL header (dead-but-compiled)
## Context
First stage of Phase 27 (networking). ADR 013 (frozen) fixes the target network architecture: POSIX sockets → BSD layer → vendored lwIP → per-medium HALs, with `hal_wifi.h` the control-plane HAL that does NOT yet exist (confirmed absent; `hal_eth.h` and `hal_phy.h` already exist). This stage introduces that seam **dead-but-compiled** — nothing calls it yet — exactly as OSAL S1 introduced `osal.h`. It changes no behaviour, touches no ABI, and is board-safe by construction (no code path reaches the new symbols, so a no-PSRAM regression is impossible). It unblocks N2, which will rewire `drv_wifi.c` off raw FreeRTOS (`portMUX`/event-groups) onto OSAL primitives + this HAL.

Invariant for every Phase 27 stage, this one included: no `abi.h` bump, additive symbols only, internal-signature migrations only. A stage that finds itself needing an `abi.h` bump has exceeded its scope and must stop and sequence behind the held OSAL S3 (PR #69, 3→4) — two un-merged branches both claiming ABI 4 is the failure mode to prevent.

## Scope
A new kernel header `kernel/duneos_kernel/include/duneos/hal_wifi.h` exposing the ADR 013 control-plane surface, plus an ESP-IDF-backed implementation `arch/xtensa_esp32s3/hal/hal_wifi.c` appended to `DUNEOS_KERNEL_SRCS` by one line in `arch/xtensa_esp32s3/arch.cmake`. No caller is added. `drv_wifi.c`, `drv_raw80211.c`, `symbols.c`, `abi.h` are untouched. A one-line ROADMAP.md entry records N1.

## Acceptance criteria
- [ ] AC1 — `kernel/duneos_kernel/include/duneos/hal_wifi.h` exists and exposes exactly the ADR 013 control-plane surface: `hal_wifi_init`, `hal_wifi_scan`, `hal_wifi_connect_sta`, `hal_wifi_disconnect`, `hal_wifi_start_ap`, `hal_wifi_get_rssi`, `hal_wifi_set_event_cb`, plus `hal_wifi_tx_packet` and an RX callback, with no `esp_wifi`/`esp_netif`/`cyw43` type appearing in the header. Verify: `grep -L 'esp_wifi\|esp_netif\|cyw43' hal_wifi.h` lists the file; grep finds each named prototype.
- [ ] AC2 — the header parses standalone with no ESP-IDF present: `xtensa-esp32s3-elf-gcc -fsyntax-only -I kernel/duneos_kernel/include kernel/duneos_kernel/include/duneos/hal_wifi.h` (or host `gcc` with the same `-I`) exits 0. Mirrors the osal.h AC1 standalone-parse check.
- [ ] AC3 — `arch/xtensa_esp32s3/hal/hal_wifi.c` implements every prototype as a thin wrapper over `esp_wifi`+`esp_event`, returns ADR-001 `0`/`-errno` (never aborts, never an `esp_err_t`), and is appended to `DUNEOS_KERNEL_SRCS` in `arch/xtensa_esp32s3/arch.cmake` inside the existing xtensa triple-guard so the requirements phase populates it. Verify: grep the append line; the build includes the object.
- [ ] AC4 — behaviour-neutral: `drv_wifi.c`, `drv_raw80211.c`, `symbols.c` are unchanged by this stage (no caller yet). Verify: `git diff --stat` for this stage lists only the new header, the new `.c`, the one `arch.cmake` line, and the ROADMAP line.
- [ ] AC5 — `DUNEOS_ABI_VERSION` is still `3` and the exported symbol table is byte-identical. Verify: `git diff abi.h kernel/duneos_kernel/src/symbols.c` is empty.
- [ ] AC6 — the kernel builds clean with no new warning on BOTH boards: `m5stack-cardputer` (no-PSRAM) and `lilygo-t-embed-cc1101` (PSRAM). This is the gate for N1; a board run is not required because no code path reaches the new symbols. (CI's multi-board kernel-build matrix covers this.)

## Out of scope
- Any edit to `drv_wifi.c`, `drv_raw80211.c`, `symbols.c`, or any app — N1 adds no caller (that is N2).
- Any `abi.h` bump or symbol-table change — additive/internal only (see the Context invariant).
- lwIP vendoring (N3), native `duneos_vfs` / `poll()`/`select()` / `vfs.h` migration (N4), netif config API (N5).
- Any `esp_netif`/lwIP header appearing in the HAL header (ADR 013 forbids it).

## Risks
- The header must not leak `esp_wifi`/`esp_netif` types or it defeats the ADR 013 decoupling; AC1 greps for this.
- The `.c` must be appended inside the xtensa triple-guard in `arch.cmake` (`CONFIG_IDF_TARGET_ARCH_XTENSA` / `IDF_TARGET_ARCH` / `DUNEOS_ARCH`), or `DUNEOS_KERNEL_REQUIRES` is not populated during the requirements phase and arch headers go missing at compile — the documented arch.cmake-guard pitfall.
- Struct shapes (`hal_wifi_config_t`, `hal_wifi_ap_info_t`): define them now from ADR 013's sketch so N2 is a pure rewire with no header churn (Q1 default).

## Open questions
- Q1 — Freeze `hal_wifi_config_t` / `hal_wifi_ap_info_t` struct shapes in N1, or defer to N2 when the first caller appears? Default: define them in N1 from ADR 013's signatures, so N2 is a pure rewire with no header churn.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

Files scope: kernel/duneos_kernel/include/duneos/hal_wifi.h, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/arch.cmake, ROADMAP.md

## Roadmap record

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps its first sentences.

- [x] **`kernel/duneos_kernel/include/duneos/hal_wifi.h`**: pure C interface — `hal_wifi_init/scan/connect_sta/disconnect/start_ap/get_rssi/set_event_cb` + `hal_wifi_tx_packet` + an RX callback. No esp_wifi / cyw43 type. **N1 (2026-12): header + `arch/xtensa_esp32s3/hal/hal_wifi.c` backend landed dead-but-compiled — no caller yet. N2 (2026-12, done): `drv_wifi.c` now routes active scan / STA associate / plain disconnect / RSSI read through this seam (`hal_wifi_scan`/`connect_sta`/`disconnect`/`get_rssi`) and uses OSAL for every critical section, signal and timeout — all direct FreeRTOS primitives removed (`specs/SPEC-net-n2-drv-wifi-osal.md`, ABI-neutral). esp_netif / esp_event / the ip_info handler / esp_wifi_stop / get_mac / the survey scan stay raw until N3.**
