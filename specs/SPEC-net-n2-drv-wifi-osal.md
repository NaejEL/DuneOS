Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/net/drv_wifi.c, specs/SPEC-net-n2-drv-wifi-osal.md, ROADMAP.md
Depends on: Phase 26 OSAL (merged), N1 hal_wifi seam (merged)
Priority: medium (Phase 27 networking, next stage)

# SPEC-net-n2 — Phase 27 N2: rewire drv_wifi.c onto OSAL + the hal_wifi seam

## Context
Phase 27 networking, stage N2. ADR 013 (frozen) fixes the target: POSIX sockets → BSD layer → vendored lwIP → per-medium HALs. OSAL (Phase 26, merged) gives `duneos/osal.h`; N1 (merged) added the `hal_wifi.h` control-plane seam + `arch/xtensa_esp32s3/hal/hal_wifi.c`, dead-but-compiled. Phase 26 S2 deliberately left `kernel/duneos_kernel/src/drivers/net/drv_wifi.c` on raw FreeRTOS (`specs/SPEC-osal-s1-seam.md:46`, Group B). N2 now (a) replaces every direct FreeRTOS primitive in drv_wifi.c with OSAL, and (b) routes the control-plane operations the seam covers 1:1 through `hal_wifi.h`. It is ABI-neutral and implementation-only. Measured against origin/main (post-#75, ABI 5) by direct Read/Grep.

The seam is intentionally lossy for N2: its event callback delivers only an int event code (no `ip_event_got_ip_t`), it does not create the esp_netif, and it has no stop/get_mac/passive-scan entry points. Therefore drv_wifi legitimately keeps `esp_netif`, `esp_event`, the `ip_info` capture handler, `esp_wifi_stop`/`get_mac`, and the passive survey-scan on raw `esp_wifi` until N3 (lwIP vendoring, ADR 013 §143/§146) removes them wholesale. N2 does NOT grow the N1 HAL surface.

## Scope
- `drv_wifi.c`: `portMUX`→`osal_spinlock_t`/`osal_critical_*` (with `OSAL_SPINLOCK_INIT`); the two event groups (`s_evg` connect bits `EV_CONNECTED`/`EV_FAIL`, `s_netif_evg` persistent IP flag `EV_NETIF_UP`) → OSAL binary/counting semaphores plus a state flag held under the existing critical section, **preserving the level-triggered "already-have-IP returns immediately" fast path**; `TickType_t`/`pdMS_TO_TICKS`/`portMAX_DELAY` → `timeout_ms`/`OSAL_WAIT_FOREVER`; drop `freertos/FreeRTOS.h`, `freertos/event_groups.h`, `freertos/portmacro.h`.
- `drv_wifi.c`: route through the seam where it is a clean 1:1 — active scan via `hal_wifi_scan`, STA association via `hal_wifi_connect_sta`, plain disconnect via `hal_wifi_disconnect`, RSSI read via `hal_wifi_get_rssi`. (Decision Q1 = option (a): route only the clean 1:1 imperative calls; keep esp_netif + esp_event + ip_info + survey + stop/get_mac on raw esp_wifi until N3. The bring-up prefix MAY stay on raw calls — do not force `hal_wifi_init` if it would require also moving esp_netif creation.)
- Preserve the `-ENOMEM` heap watermark pre-flight unchanged and ahead of any radio bring-up.

## Decisions (open questions resolved with planner defaults)
- Q1 → option (a): minimal, non-lossy, strictly-N2 cut. OSAL migration complete + grep-gated; the seam gains real callers (scan/connect/disconnect/rssi); no behaviour (IP capture, passive survey, stop) is lost. drv_wifi keeps esp_netif/esp_event until N3.
- Q2 → keep `duneos_wifi_survey`'s active+passive scan on raw `esp_wifi_scan_start`; `hal_wifi_scan` only does active NULL-config, and adding a scan-type parameter is unsanctioned N1-surface growth.

## Acceptance criteria
- [ ] AC1 — `grep -nE 'portMUX|portENTER_CRITICAL|portEXIT_CRITICAL|xEventGroup|EventGroupHandle|xSemaphore|xQueue|xTaskCreate|vTaskDelay|pdMS_TO_TICKS|portMAX_DELAY|TickType|freertos/' kernel/duneos_kernel/src/drivers/net/drv_wifi.c` returns **zero hits** (mirrors OSAL S2 AC3).
- [ ] AC2 — drv_wifi.c includes `duneos/osal.h` and uses OSAL for every critical section, signal and timeout; `grep` finds `osal_critical_`, `osal_sem_` (or `osal_queue_`), and `OSAL_WAIT_FOREVER`.
- [ ] AC3 — drv_wifi.c includes `duneos/hal_wifi.h` and calls at least `hal_wifi_scan`, `hal_wifi_connect_sta`, `hal_wifi_disconnect`, `hal_wifi_get_rssi`; `grep -c 'hal_wifi_' ≥ 4` (the seam now has a live caller — N1's "no caller yet" is lifted).
- [ ] AC4 — ABI untouched: `git diff -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/include/duneos/wifi.h` is empty; `DUNEOS_ABI_VERSION` stays `5`.
- [ ] AC5 — no VFS/mount change: `grep -nE 'esp_vfs|VFS_MAX_COUNT|register_fd_range|duneos_vfs_register' kernel/duneos_kernel/src/drivers/net/drv_wifi.c` returns nothing; `CONFIG_VFS_MAX_COUNT` in sdkconfig.defaults unchanged.
- [ ] AC6 — the `-ENOMEM` watermark survives: the `heap_caps_get_free_size`/watermark check is still present and still precedes any radio bring-up call.
- [ ] AC7 — kernel builds clean with no new warning on BOTH `m5stack-cardputer` (no-PSRAM) and `lilygo-t-embed-cc1101` (PSRAM) via the CI kernel-build matrix; `python -m pytest tools/dbt/tests -q` stays green; qemu-smoke stays green.
- [ ] AC8 (hardware, manual) — on a WiFi board: `duneos_wifi_scan` lists APs; `duneos_wifi_sta_connect` to a known AP returns 0 and acquires an IP (`duneos_netif_wait_ip`/`get_info` show it); a failed/timed-out connect returns -1 and leaves the radio disconnected (disconnect-abort race intact); a late `duneos_netif_wait_ip` after IP is up returns immediately; klog shows no stack-canary trip and no WDT reboot.

## Out of scope
- Removing `esp_netif` / `esp_netif_create_default_wifi_sta` and the `struct netif` registration — N3 (lwIP vendoring), held for separate approval (ADR 013 §143).
- The IP-event `ip_info` capture path and reimplementing `duneos_netif_wait_ip` over `struct netif` flags — N3 (ADR 013 §146); its raw `esp_event` handler stays for now.
- `hal_wifi_tx_packet` / `hal_wifi_set_rx_cb` data-path wiring — N3+.
- Native VFS / poll / BSD-socket work — N4.
- Any new HAL surface beyond what N1 shipped (passive-scan config, get_mac, stop, ssid read).
- `drv_raw80211.c`, `symbols.c`, `abi.h`, any app, bspgen-generated files.

## Risks
- Event-group→semaphore re-expression is the only behaviour-changing part; the persistent level-triggered IP flag and the connect/disconnect-abort race are hardware-only and not covered by CI — AC8 gates them on a board. A plain binary semaphore is edge-triggered; the re-expression MUST preserve "already-have-IP returns immediately".
- LEG-37: compiled into every WiFi board; CI builds both boards but the live WiFi path runs only on hardware. Keep no new boot-path struct locals.
- Forgetting the watermark or reordering it after bring-up reintroduces the abort path (CLAUDE.md) — AC6.
- Host-test divergence (osal_pthread vs freertos): keep any new host test to logic that does not depend on ISR/event-task context.
