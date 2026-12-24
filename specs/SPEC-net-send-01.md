# SPEC — NET-SEND-01: small-block TCP senders run at link speed

Status: APPROVED (owner decision 2026-12-23: small sends must be fast; orchestrator kept every default)
Blocking questions: none
Files scope: tests/host/.gitignore, project/legacy-audit.md, specs/SPEC-net-send-01.md, platform/esp_idf/setup.cmake, platform/esp_idf/duneos_entry/CMakeLists.txt, apps/user/test_netmem/probe_core.c, apps/user/test_netmem/probe_core.h, apps/user/test_netmem/test_netmem.c, tests/host/test_netmem_probe.c, tests/host/test_vfs_socket.c, tests/host/Makefile, tests/board/net_send_source.yaml, tests/board/net_send_sink.yaml, tests/board/net_ram_source.yaml, tools/dbt/tests/test_lwip_options.py, tools/dbt/tests/test_net_ram_board_scripts.py, .github/workflows/ci.yml, docs/adr/013-network-architecture.md, docs/dev/network-memory.md, docs/dev/networking.md, project/net-ram-ledger.md, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, project/roadmap/platform.md, project/roadmap/board-runs-pending.md, project/roadmap/board-runs-passed.md, ROADMAP.md, CHANGELOG.md
Depends on: MAIN-FIX-02 (merged, #301). NET-SVC-01 (`wget`, `web_hello`) is not on main and is not required (AC10).
Delivered when: the verifier approves AC1-AC7 AND, before merge, the orchestrator's board runs AC8-AC11 pass and are recorded (what every networked board links changes, LEG-37).
Verified: factory-run-20261223-135757

## Context

**Owner decision (2026-12-23):** apps that send by small blocks must be fast too. MAIN-FIX-02 fixed only the probe. CardPuter to T-Embed measured 184-185 kB/s with 2880 B sends and 15-20 kB/s with 1024 B sends (`specs/SPEC-main-fix-02.md`, "Board runs round 3").

**What paces the transfer** (ESP-IDF v6.0.1, `components/lwip/lwip/src`):
1. **The writable threshold.** `sdkconfig.defaults:113-114` sets window and send buffer to 2880 B (2 MSS). `opt.h:1409` then makes `TCP_SNDLOWAT` 2879. A socket reads writable again only when every byte is acknowledged (`api/api_msg.c:393`, `:427`, `:1818`).
2. **The segment layout.** 1024 + 1024 + 832 B leave as segments [1024, 1440, 416]. Nagle holds the second block (`core/tcp_out.c:1347`), then the full buffer releases everything (`tcp_do_output_nagle`, `priv/tcp_priv.h:100`).
3. **The receiver's delayed ACK.** lwIP acknowledges every second segment at once (`tcp_ack`, `tcp_priv.h:449`; `tcp_in.c:1666`). An odd last segment waits for the 250 ms fast timer (`tcp_priv.h:117-121`). Reading the data does not help: the window update needs 1440 B (`core/tcp.c:947`).

**Blocking sends are hit too.** DuneOS does not use lwIP's blocking write, which refills on every ACK. `xfer()` (`kernel/duneos_kernel/src/vfs/vfs_socket.c:206`) makes `MSG_DONTWAIT` attempts and waits for writability in `block_step()` (`:147`), so it waits on the same 2879 B threshold.

**Evidence.** The planner ran ESP-IDF's unmodified `tcp.c`, `tcp_in.c` and `tcp_out.c` on a PC. The netconn write and readiness rules were re-implemented around them; the link was 3 ms one way at 20 Mb/s. It reproduces the two bench figures. It is a simulation, not a capture. kB/s:

| `TCP_SNDLOWAT` | Sender | 256 B | 1024 B | 1440 B | 2880 B |
| --- | --- | --- | --- | --- | --- |
| 2879 (today) | non-blocking, until `EAGAIN` | 180 | **12** | 183 | 183 |
| 2879 (today) | blocking | 23 | **19** | 183 | 183 |
| 2879 (today) | one send per wake | 1 | **8** | 169 | 183 |
| 1440 (`TCP_MSS`) | one send per wake | 6 | **8** | 169 | 183 |
| 0 | all three | 187 | 187 | 187 | 187 |

A sweep of 87 block sizes (128 to 2880 B) at one-way delays of 1, 5 and 15 ms compared each value with today's 2880 B rate. Slow means under 60 % of it:
- With 1439, 959, 720, 360 or 180, one-send-per-wake senders still have 38, 25, 20, 16 and 5 slow sizes (1 and 5 ms).
- With **0**, no size is slow in any mode.

**In-tree senders.**
- `sdk/net/httpd.c` sends until `EAGAIN` and streams files in 512 B pieces (`send_all` `:296`, `pump` `:361`, `httpd.h:37`). That is a slow size today (12 kB/s simulated).
- `tcp_client` and `telnet_shell` use blocking sends. `httpc` sends one small request.
- `wget` and `web_hello` exist only on `factory/net-svc-01`.
- No in-tree code sets `TCP_NODELAY`.

**Linux.** `sk_stream_wspace` calls a socket writable once about a third of the send buffer is free, and that buffer is tens of KiB. Nagle against delayed ACK exists there too, and apps avoid it with `TCP_NODELAY`. Copying "a third" (959 B here) still leaves slow sizes, because the buffer is only two segments.

**Candidate fixes:**

| Fix | RAM | Reachable without patching ESP-IDF | Verdict |
| --- | --- | --- | --- |
| `TCP_SNDLOWAT=0` for ESP-IDF's lwIP | 0 B resident | Yes. `opt.h:1408` honours a definition, and `target_compile_definitions()` on the lwIP component is ESP-IDF's documented method (`docs/en/api-guides/lwip.rst`). The hook header does not work: `api_msg.c` never includes it. No Kconfig option exists. | **Chosen** |
| Own rule in `sk_poll` (`vfs_socket.c:297`) | 0 B | Partly. lwIP raises no wake event below its threshold, and the kernel would read the PCB outside lwIP's lock. | Rejected |
| Coalescing in the socket layer | A buffer per socket | Yes | Rejected: lwIP already coalesces its unsent queue |
| Shorter delayed ACK (`CONFIG_LWIP_TCP_TMR_INTERVAL=100`) | 0 B | Yes, but it also scales the retransmission timers | Rejected: 12 becomes 29 kB/s, and only towards a DuneOS receiver |
| `TCP_NODELAY` alone | 0 B | Already supported (`duneos/socket.h:71`) | Rejected as the fix: blocking 1024 B reaches 31 kB/s |
| 5760 B send buffer | About +3 KiB at peak per sending connection | Yes | Q2 |

## Scope

- ESP-IDF's lwIP is built with `TCP_SNDLOWAT` 0 on every board. The setting lives under `platform/esp_idf/` (ADR 065) and is recorded in ADR 013's lwIP options record.
- `test_netmem source` gains an optional sender mode after the chunk: `fill` (today's behaviour, default), `block` (blocking sends) and `one` (one send per writable wake). The stats line names the mode.
- Host model, bench scripts, developer documentation and the NET-RAM ledger follow.

## Acceptance criteria

- [ ] AC1 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16. On each, the `api_msg.c` entry of `compile_commands.json` defines `TCP_SNDLOWAT` exactly once, as 0. On the CardPuter, the disassembly of `sent_tcp` and `lwip_netconn_do_writemore` no longer compares with 2879. No file of ESP-IDF is modified.
- [ ] AC2 — ADR 013's options record has a `TCP_SNDLOWAT` row (value 0, with the reason). `tools/dbt/tests/test_lwip_options.py` fails when the row and the definition under `platform/esp_idf/` differ, or when either is missing.
- [ ] AC3 — The segment model in `tests/host/test_netmem_probe.c` takes the low-water mark as a parameter and models Nagle, the ACK of every second segment, the delayed ACK and the three sender modes.
  - With 2879, 1024 B stays under 25 kB/s in `fill` and `one`, and `block` (modelled as `xfer()` sends: a short write, then a wait only when nothing fit) stays well under the 0-mark rate (amended in the build cycle: the honest model gives `block` about 45 kB/s, because each 2880 B round of 1024/1024/832 B meets the delayed-ACK tick at a varying parity).
  - With 1440, `one` at 1024 B is still under 25 kB/s.
  - With 0, every block size from 128 to 2880 B in steps of 32 reaches at least 60 % of the 2880 B rate in all three modes.
- [ ] AC4 — `tests/host/test_netmem_probe.c` covers parsing of `fill`, `block` and `one`, the default, the refusal of any other word, and the stats line with its mode. Existing `source` command lines keep their meaning.
- [ ] AC5 — `tests/host/test_vfs_socket.c` gains a case where the fake lwIP frees its send space in pieces smaller than the remaining data. A blocking send returns the full count, never waits inside lwIP and allocates nothing.
- [ ] AC6 — `docs/dev/network-memory.md` ("Sending on a TCP socket with `select()`", `:170`) and `docs/dev/networking.md` state in product terms:
  - a TCP socket is writable as soon as one byte is free;
  - a non-blocking send may be short, and the app sends the rest later;
  - when `TCP_NODELAY` is useful (small messages that expect an answer).

  The old "writable only when empty" text is gone, and `test_wiki_is_product_docs.py` passes.
- [ ] AC7 — `python3 tools/dbt.py test` and `make -C tests/host test` pass on the committed tree. The CI pytest floor rises by the number of tests added.
- [ ] AC8 — **Throughput (orchestrator).** CardPuter and T-Embed, both directions, `test_netmem source` for 15 s per cell. Chunks 256, 512, 1024, 1440 and 2880, in modes `fill`, `block` and `one`. The 1024 B cells are the median of three runs. The parent kernel is measured in the same session at 1024 and 2880 B. Targets:
  - 1024 B: **at least 100 kB/s** in all three modes and both directions.
  - Every other cell: at least 60 % of the same direction's 2880 B `fill` rate.
  - 2880 B `fill`: no more than 10 % below the parent kernel.
  - The sink's own byte count agrees within 5 %.
- [ ] AC9 — **RAM.**
  - `dbt ram-ledger static --board <board> --check` passes for the CardPuter and the T-Embed. The link maps show the same `.data` and `.bss` totals before and after.
  - On both boards, before and after: `free` idle, eight open TCP sockets, one idle connection, and `source-peak` for 1024 B in each mode. Idle, open-socket and idle-connection figures stay within 256 B.
  - The peak difference is recorded in `project/net-ram-ledger.md`. If the measured per-connection peak moves, `ram_budget.yaml` is updated.
- [ ] AC10 — **HTTP.** `test_netmem get` of the page served by `ap_smoke`, and of a 1 MiB file served by the PC, returns status 200 and the full body. Time is no more than 10 % above the parent kernel (median of three). If NET-SVC-01 is on main at run time, `wget` of the same file and of `web_hello`'s page is run as well.
- [ ] AC11 — **LEG-37.** Three cold boots each on the CardPuter, T-Embed, M5Stack Core and Guition, with `tests/board/smoke.yaml` green. No canary, watchpoint, watchdog or `alloc failed` line, and boot-stack margin of at least 844 B. A board not on the bench gets a row in `project/roadmap/board-runs-pending.md`, and the owner decides on the merge.

## Out of scope

- Send buffer, receive window, TCP timers, mailbox sizes and any other lwIP option; vendoring lwIP (ADR 078).
- `kernel/**`, `arch/**`, `libdune/**`, `sdk/**`, the ABI, and other apps.
- bspgen-generated files and `sdkconfig.defaults`.
- The "TCP stall under load" row of `project/roadmap/platform.md`. AC8's T-Embed to CardPuter figures are added to it as evidence only.

**Builder rules.**
- Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git commit --amend`.
- Never create or remove a worktree or a clone.
- Never commit or restore `dependencies.lock`.
- Every cycle runs with `--no-ship`.
- Commit before running tests that read the git index.
- `docs/` is product documentation: no ticket IDs, phases or board runs.
- No builds under `/tmp`.
- Never open a serial port; board runs are the orchestrator's.
- `test_netmem` reaches a board through a temporary, untracked flash profile, never through the SD card.

## Risks

- **More short sends.** With one byte free, a non-blocking send can move a few bytes. An app that treats a short send as an error breaks more often than today, where 832 B of 1024 is already common. AC6 documents it.
- **More wakes.** In simulation, a 1024 B `one` sender wakes about twice per segment. The rate stays limited by the ACKs. AC8 records wakes per second.
- **In-flight memory.** 0 B resident, but a one-block-per-wake sender now fills the buffer. Its simulated peak goes from 3104 to about 4680 B per sending connection (64-bit host structures). Senders that already fill the buffer with small blocks peak at 4624 B today. AC9 measures it, and the M5Stack Core has the least margin.
- **The definition could silently vanish** in an ESP-IDF or build-system change, leaving a slow but working network. AC1 and AC2 guard it.
- **Simulation is not radio.** Losses and other peers' ACK policies are not modelled; AC8 decides.

## Open questions

- Q1 — Threshold value: (a) 0; (b) `TCP_MSS`, as first suggested; (c) a third of the buffer, as Linux does.
  Default: (a). It is the only value with no slow block size in the sweep. (b) and (c) fix senders that write until `EAGAIN` and blocking senders, but not one-send-per-wake ones.
- Q2 — Also enlarge the send buffer to 5760 B? Price: about 3 KiB more per sending connection at peak (simulated 7728 against 4656 B), 0 B idle. In simulation the rate is the same, since the peer's 2880 B window is the limit.
  Default: no.
- Q3 — Set `TCP_NODELAY` in `httpd`, `httpc` or `telnet_shell`?
  Default: no. `httpd` closes after each response, which releases the last segment, and `httpc` sends a single request. It stays an app's choice, documented by AC6.
- Q4 — Compile the real lwIP TCP sources in the host suite instead of a model?
  Default: no. The CI host job has no ESP-IDF, and a gate that skips proves nothing. Revisit when lwIP is vendored.
- Q5 — If one direction's own 2880 B rate is below 170 kB/s for another reason, does 1024 B at 100 kB/s still gate the merge?
  Default: the 1024 B target for that direction becomes 60 % of its measured 2880 B rate, and the slow direction gets its own roadmap row.

## Orchestrator note (2026-12-23)
- Starts from origin/main 67b6ca3b. A `git merge` of main later is the orchestrator's.
- The value is a build definition on ESP-IDF's lwIP component, the way its documentation gives (`docs/en/api-guides/lwip.rst`): no file of ESP-IDF changes.
- `dbt` builds one board at a time from `.duneos_board`: for AC1 the builder and the verifier may write that untracked file, and put `m5stack-cardputer` back at the end.
- Board runs are the orchestrator's.
