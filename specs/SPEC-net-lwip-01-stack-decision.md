Status: APPROVED (owner, 2026-12-17: option A)
Blocking questions: none
Files scope: docs/adr/013-network-architecture.md, ROADMAP.md, CLAUDE.md, project/port-inventory.md, kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/socket.h, tools/dbt/tests/**, docs/dev/architecture.md
Depends on: SPEC-net-n3-kernel-owns-wifi-netif (#202), SPEC-osal-04-wifi-blob-behind-hal
Delivered when: the owner approves the ADR 013 addendum (this spec's PO gate is the decision the milestone asks for, `ROADMAP.md:1872-1886`).

# SPEC — NET-LWIP-01: the lwIP decision before the port, and the work it needs either way

## Context

- **What is frozen and what was deferred.**
  - ADR 013 freezes "POSIX sockets + vendored lwIP + per-medium HAL + `struct netif` as the registry". Its vendoring clause reads: "`third_party/lwip` … Decision binding from Phase 27. Until then, ESP-IDF's lwIP is fine on ESP32-S3" (`docs/adr/013-network-architecture.md:105`).
  - ROADMAP Phase 27 lists the submodule and dropping IDF's `lwip` component (`ROADMAP.md:1827-1830`).
  - N3 kept IDF's bundled lwIP by owner decision (2026-12-12, SPEC-net-n3 "Decisions").
  - The 2026-12-17 milestone decision requires the vendoring **decision** before the port, "whichever way it goes".
- **How DuneOS touches lwIP today** (N3 branch):
  - `wifi_netif.c:16-22`: dhcp, etharp, netif, netifapi, pbuf, tcpip;
  - `drv_wifi.c:36,40`: `lwip/tcpip.h` plus IDF's `lwip_default_hooks.h`. OSAL-04 moved these to `arch/xtensa_esp32s3/hal/lwip_start_idf.c`;
  - `symbols.c:28-30`: sockets, netdb, inet, with the socket exports at `:504-522` (`lwip_*` functions under `SYM_P(…, DUNEOS_PERM_NET)`);
  - `arch/xtensa_esp32/hal/hal_eth.c:23,80-196`: still `esp_netif` for plain-ESP32 Ethernet.
- **App-facing contract.** `kernel/duneos_kernel/include/duneos/socket.h:8-13` hand-copies the ESP-IDF v6.0.1 lwIP layout: `sa_len` at offset 0, `sa_family` a `u8` at offset 1, `FD_SETSIZE 64`, `SOL_SOCKET 0xfff`, … Nothing checks that copy against the lwIP actually compiled.
- **lwIP options** come from `sdkconfig.defaults:106-112`: IPv6 off, 8 sockets, mailbox sizes, 2880 B windows.
- **ESP-IDF's dependency graph.**
  - IDF's `lwip` component is the esp-lwip fork of lwIP 2.2.0 (development snapshot: `components/lwip/lwip/src/include/lwip/init.h:53-61`). It adds the IDF port: `port/freertos` sys_arch, `port/esp32xx/vfs_lwip.c` (the socket fd range in `esp_vfs`), `hooks`, `sockets_ext.c`, plus `apps/dhcpserver` and `sntp`.
  - `esp_wifi` REQUIRES `esp_netif` and PRIV_REQUIRES `lwip` (`esp_wifi/CMakeLists.txt:78-80`).
  - `esp_netif`, `esp_common` (`:27`) and `esp_libc` (optional public requirement, `:172-174`) also compile against it.
  - So on ESP-IDF, any other lwIP must **shadow** the `lwip` component and satisfy esp_netif's use of the esp-lwip extensions.
- **What the targets need.**
  - **ESP32-P4 (Phase 28)**: ESP-IDF, RISC-V, no radio, an ESP32-C6 companion on the Guition board (`ROADMAP.md:2150`). IDF's lwIP is the same component on the P4. WiFi comes through `esp_hosted`/`esp_wifi_remote`, which are built against IDF's `lwip`/`esp_netif`. Whether they expose the raw-frame hooks N3's data path needs (`esp_wifi_internal_tx`/`reg_rxcb`, `hal_wifi.c:258-275`) is unverified. That question is independent of who owns lwIP.
  - **RP2040 / Pico W (Phase 29)**: the pico-sdk carries upstream lwIP plus its own `pico_lwip`/`cyw43_arch` glue. ADR 013 wants DuneOS's own lwIP there. Note the conflict: `ROADMAP.md`'s Pico W board item says "the app drives the CYW43 in userspace", while ADR 013 says it is a `wifi_cyw43.c` kernel driver.
  - **`dbt sim` / host**: needs some stack for socket tests. Options are lwIP's unix port, IDF's `port/linux`, or the host's sockets.
  - **STM32** (later): ADR 013 says Cube ships no TCP/IP stack. Re-check this when that port is scoped.

## Scope

1. Record the decision as an ADR 013 addendum: the options, the choice and the trigger for vendoring.
2. Make it concrete in the tree with the work that is needed whichever option is chosen, so that changing stacks later is local:
   - lwIP include confinement;
   - no IDF-specific lwIP identifiers in portable kernel code;
   - a compile-time freeze of the app socket ABI against the lwIP actually compiled;
   - one record of the lwIP options DuneOS depends on.
3. Update ROADMAP Phase 27 and the port inventory.

## Design — options and recommendation

| Option | What it means | For the P4 | For non-ESP ports | Cost and risk |
| --- | --- | --- | --- | --- |
| **A — IDF's lwIP on ESP-IDF targets behind a narrow seam; upstream lwIP vendored at the first non-ESP-IDF target** | `third_party/lwip` arrives with Phase 29 / `dbt sim`, pinned to the lwIP release that matches IDF's (2.2.x), with a DuneOS port (`sys_arch` on the OSAL, DuneOS-owned options). | Nothing extra: the same component works on RISC-V. `esp_hosted` keeps its expected stack. | One port to write, once, against a confined seam. | Two lwIP builds across targets: same API and options, not the same bytes. Divergence is contained by the socket ABI freeze and the options record. |
| **B — Vendor upstream lwIP now, everywhere** | A project `lwip` component shadows IDF's. | It must keep IDF's port pieces (`vfs_lwip.c`, hooks, `sockets_ext`, dhcpserver) or stub `esp_netif`, which `esp_wifi` requires. `esp_hosted` is also built against it. | Same stack everywhere. | In practice a fork of IDF's `lwip` component, re-merged on every ESP-IDF upgrade. Re-validates every board's network path (LEG-37) for no new capability. |
| **B' — Vendor espressif/esp-lwip** | The fork as a submodule. | As A. | Brings ESP-specific patches to non-ESP ports. | Only the name of who owns it changes. |
| **C — Another stack** (picoTCP, …) | — | — | — | Already rejected by ADR 013 (smaller community, no ESP/pico integration). The `struct netif`-as-registry decision would need rework. |
| **D — Each SDK's own lwIP** | pico-sdk's on RP2040, Cube's on STM32. | As A. | Per-SDK versions and options. | Contradicts ADR 013's "same stack, same behaviour". |

**Recommendation: A.**
- The port the milestone gates is an ESP-IDF port, so vendoring now buys it nothing.
- `esp_wifi` and `esp_hosted` are built against IDF's `lwip`, and replacing it means forking it (`esp_wifi/CMakeLists.txt:78-80`).
- The portability ADR 013 wants comes from the seam (`struct netif` owned by DuneOS since N3, sockets exported by the kernel, app ABI frozen), not from whose copy of lwIP sits underneath.
- Vendoring then happens once, for the first target that has no lwIP of its own to reuse, against an interface already confined.

**This amends ADR 013:105.** The vendoring trigger moves from "binding from Phase 27" to "binding from the first non-ESP-IDF target". The "same stack everywhere" goal is restated as same lwIP API, same version line, same DuneOS options record and frozen app ABI.

**Needed before the port under either option (P1-P7):**

- **P1.** The ADR 013 addendum and the ROADMAP rewording.
- **P2.** lwIP include confinement to an allow-list: `wifi_netif.c`, the ESP-IDF stack-start file from OSAL-04, the socket export block in `symbols.c`, the future Ethernet netif file, and the future native VFS socket bridge.
- **P3.** No `lwip_default_hooks.h`, `esp_netif*`, `CONFIG_LWIP_*`, `sockets_ext`/`vfs_lwip` identifiers under `kernel/`. They go to `arch/`, which OSAL-04 does for `drv_wifi.c`.
- **P4.** A socket ABI freeze: `_Static_assert`s in one kernel translation unit, tying every `duneos/socket.h` layout and constant to the compiled lwIP. That covers `sockaddr`/`sockaddr_in` size and offsets (`sin_len` 0, `sin_family` 1, `sin_port`, `sin_addr`), `struct addrinfo` offsets, `fd_set` size and `FD_SETSIZE`, and each `AF_*`, `SOCK_*`, `SOL_SOCKET`, `SO_*`, `IPPROTO_*`, `MSG_*`, `EAI_*` value the header defines.
- **P5.** A DuneOS lwIP options record, as a table in the ADR addendum, with `sdkconfig.defaults:106-112` as its ESP-IDF realisation.
- **P6.** Plain-ESP32 Ethernet moved off `esp_netif` onto a kernel-owned `struct netif`, like N3. This also closes the `duneos_netif_wait_ip()` Ethernet gap (`ROADMAP.md` Phase 27 RMII bullet). Separate slice (Q2).
- **P7.** Native `duneos_vfs` (Phase 27) designed to own socket fds itself, not through `vfs_lwip.c`'s lazy fd-range registration (the CLAUDE.md VFS-slot lesson). This is a constraint on that spec, recorded here.

## Acceptance criteria

- [x] AC1 — `docs/adr/013-network-architecture.md` has a dated addendum containing: the options table above (A/B/B'/C/D, each with its P4 and non-ESP consequence), the retained option, the new vendoring trigger, the options record (P5), and the P4 WiFi data-path question stated as open. `:105` is amended in the same edit, and every other statement of "vendored in Phase 27" in the tree is corrected (`grep -rn "third_party/lwip" docs ROADMAP.md CLAUDE.md` checks that no stale claim is left).
- [x] AC2 — `ROADMAP.md` Phase 27 "Vendoring lwIP" (`:1827-1830`) and the milestone line (`:1883-1886`) reflect the decision. The milestone item "lwIP vendoring decision" is ticked. The vendoring checkboxes move to the first non-ESP-IDF phase.
- [x] AC3 — `tools/dbt/tests/test_lwip_confinement.py` reads the git index. It fails when any file under `kernel/`, `arch/`, `libdune/` or `sdk/` outside the P2 allow-list includes a `lwip/` header, and when any file under `kernel/` contains `lwip_default_hooks`, `esp_netif`, `CONFIG_LWIP_`, `vfs_lwip` or `sockets_ext` outside comments. It passes on the tree. A negative case with a crafted file content fails.
- [x] AC4 — One kernel translation unit holds the P4 `_Static_assert`s. The kernel build passes with no new warning on `m5stack-cardputer`, `lilygo-t-embed-cc1101` and `kincony-A16` (`python3 tools/dbt.py flash kernel --build-only`). A pytest checks that every `#define` and struct field of `duneos/socket.h` is named in at least one assertion, so a new constant cannot escape the freeze.
- [x] AC5 — A pytest checks that `sdkconfig.defaults` carries every option of the P5 record with the recorded value (`CONFIG_LWIP_IPV6=n`, `CONFIG_LWIP_MAX_SOCKETS=8`, the three mailbox sizes, both windows).
- [x] AC6 — No behaviour or ABI change. `git diff` of `abi.h` and of the `SYM`/`SYM_P` rows of `symbols.c` is empty. No runtime path changes, so no board run is required unless P6 is folded in (Q2).
- [x] AC7 — `project/port-inventory.md` gains a "network stack" note: under option A, every lwIP touchpoint is `keep` for the P4 and `defer-28.5` for vendoring. `python3 tools/dbt.py port-inventory --check` passes.

## Out of scope

- Writing `third_party/lwip` or any lwIP port.
- Changing lwIP options.
- The native `duneos_vfs`, loopback `lo` and the `duneos_netif_*` config API (other Phase 27 items).
- The `esp_hosted` backend.
- P6 itself, unless Q2 folds it in.
- `socket.h` contents: it is frozen, not changed.

## Risks

- **A defers work.** If Phase 29's lwIP port lands much later, the IDF fork's behaviour (DNS, DHCP options, socket extensions) can drift from what the DuneOS port will offer. AC4 and AC5 bound that drift at the ABI and options level only, not at the behaviour level.
- **The P4 data path.** If `esp_wifi_remote` lacks raw-frame hooks, the N3 design (kernel-owned netif fed by `hal_wifi_tx_packet`/`rx_cb`) needs another P4 backend. That is true under every option, so it must be checked early in Phase 28.
- **The static asserts need the lwIP headers.** They only work in a kernel translation unit that sees lwIP. On a board without `CONFIG_DUNEOS_DRV_WIFI` the socket exports do not exist (`socket.h:15-17`). The translation unit must compile wherever lwIP is linked, including `kincony-A16`.
- **Wording.** Amending a frozen ADR: the addendum must say plainly what it supersedes (the CLAUDE.md lesson on half-corrected claims).

## Open questions

- Q1 — Which option: A, B, B', C or D.
  Default: A, for the reasons above. P1-P5 are needed under every option, so construction can start before the answer. This spec's PO approval records the choice.
  Answer: A (owner, 2026-12-17). Q2-Q4 take their defaults.
- Q2 — Fold P6 (plain-ESP32 Ethernet off `esp_netif`) into this spec, or make it a separate slice?
  Default: a separate slice (NET-ETH-01) inside the milestone. It changes a live network path on the kincony-A16 and needs that board's run, while this spec is runtime-neutral.
- Q3 — The lwIP version line for the eventual vendoring.
  Default: the upstream release matching IDF's base (2.2.x), recorded in the addendum, so both builds share one API line.
- Q4 — Resolve the Pico W contradiction (userspace CYW43 driver in the ROADMAP vs a `wifi_cyw43.c` kernel driver in ADR 013) in this addendum?
  Default: no. Record it as an open item for Phase 29, which owns it.
