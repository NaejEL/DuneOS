# SPEC — NET-SVC-01B: corrections to NET-SVC-01 after its first board runs

Status: APPROVED (orchestrator 2026-12-23)
Blocking questions: none
Priority: 3
Delivered when: the verifier approves AND the orchestrator has re-run `tests/board/net_svc_ac32_*.yaml` and `net_svc_ac34_killloop.yaml` on the CardPuter and the T-Embed, on a tree that contains LINUX-01, plus the open runs of NET-SVC-01 (Guition cold boot, the owner's AC35 session).
Files scope: specs/SPEC-net-svc-01b-board-run-corrections.md, specs/SPEC-net-svc-01-network-mode-and-web-services.md, tests/board/net_svc_*.yaml, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/include/duneos/**, arch/xtensa_esp32s3/hal/**, apps/system/hostapd/**, apps/system/dnsmasq/**, apps/system/networking/**, apps/system/bin/free/**, tests/host/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/adr/**, docs/dev/**, docs/user/**, CHANGELOG.md, ROADMAP.md, project/roadmap/**

## Context
Branch `factory/net-svc-01`. NET-SVC-01 (`specs/SPEC-net-svc-01-network-mode-and-web-services.md`) was approved by its verifier and then run on two boards; the results are in its section "Board runs round 1". This spec carries what those runs asked to change. The branch ships both specs together.

## Scope and acceptance criteria
1. **AC34, 12780 B not returned after the first WiFi use** (internal free 174772 → 161992, largest block 116736 → 73728; then stable over 5 more cycles). RAM is the priority: attribute the residue from the code and the `free` accounting (driver, lwIP, netif, daemon pools, supervisor caches), free what can safely be freed when the last interface goes down, and give the bytes per holder for what must stay. Compare with `ifconfig wlan0 down` on main, which returns about 28 KB. Only then restate the criterion as "stable from the end of the first cycle, residue ≤ the itemised figure".
2. **AC32 point 3, second `web_hello`:** the shell refuses a second background instance of one name. The point tests listening on one interface, not two instances: the board script stops the first `web_hello`, then starts `web_hello -p ap0:8080`. Do not change the shell or the slot naming here; two instances of one program is a Linux deviation recorded for an owner decision.
3. **AC32 point 5, `wget` errors on fd 2 are invisible:** wget is right. The missing part is the per-child stderr route of LINUX-01. NET-SVC-01 therefore merges after LINUX-01; do not move wget's messages to stdout. Mark the point as to be re-run on the merged tree.
4. **AC32 point 2:** the script and the AC name the interface (`ifup -n -i <file> ap0`); `-a` covers `auto` stanzas only, as Linux does.
5. **Four commands lost their exit status** (`iw join --temp` ×3, `echo … >> file` ×2 runs) although they took effect. Say from the logs (`DuneOS.harness-wt/_tmp/br/nsvc-*`, copied to `.harness/rec/nsvc/`) whether console bytes were dropped, and whether MAIN-FIX-02's CDC transmit fix or LINUX-01's relay fix covers it. If neither does, describe it for its own ticket; do not fix it here.
No board in this cycle: board runs are the orchestrator's.

## Acceptance
- [ ] AC1: a host test or a build-time figure shows each holder of the memory left after the last interface goes down, with its bytes, and the itemised sum is written in this spec next to the measured 12780 B.
- [ ] AC2: what can be freed is freed on the last `down`, with a host test of the up/down/up sequence (no double free, second start works), and nothing is freed while another interface or an open socket uses it.
- [ ] AC3: the board scripts of points 2 and 4 are corrected and accepted by the `dbt shell script` parser.
- [ ] AC4: the finding of point 5 is written here with its evidence.
- [ ] AC5: `python3 tools/dbt.py test`, `make -C tests/host test`, `buildall` and the CardPuter kernel build pass.

## Out of scope
The shell's one-instance-per-name rule, the ABI number, any board run, `boards/**`, `profiles/**`, `dependencies.lock`.
