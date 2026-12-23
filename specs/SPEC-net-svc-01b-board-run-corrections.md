# SPEC — NET-SVC-01B: corrections to NET-SVC-01 after its first board runs

Status: APPROVED (orchestrator 2026-12-23)
Blocking questions: none
Priority: 3
Delivered when: the verifier approves AND the orchestrator has re-run `tests/board/net_svc_ac32_*.yaml` and `net_svc_ac34_killloop.yaml` on the CardPuter and the T-Embed, on a tree that contains LINUX-01, plus the open runs of NET-SVC-01 (Guition cold boot, the owner's AC35 session).
Files scope: kernel/duneos_kernel/src/vfs/**, sdk/net/**, apps/system/bin/wget/**, apps/system/bin/ifup/**, apps/system/bin/ifdown/**, apps/system/bin/hostapd_cli/**, apps/user/web_hello/**, specs/SPEC-net-svc-01b-board-run-corrections.md, specs/SPEC-net-svc-01-network-mode-and-web-services.md, tests/board/net_svc_*.yaml, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/include/duneos/**, arch/xtensa_esp32s3/hal/**, apps/system/hostapd/**, apps/system/dnsmasq/**, apps/system/networking/**, apps/system/bin/free/**, tests/host/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/adr/**, docs/dev/**, docs/user/**, CHANGELOG.md, ROADMAP.md, project/roadmap/**
Verified: factory-run-20261223-094135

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

## Findings (Builder)

### AC1: the 12780 B left after the first WiFi use (CardPuter, `net_svc_ac34_killloop`)
Measured: internal free 174772 before the loop, 161992 after (12780 B), stable over five more cycles. The holders, from the code and from the NET-RAM ledger (`boards/m5stack-cardputer/ram_budget.yaml`, `network.permanent`):

| Holder | Bytes | Source | After this change |
| --- | --- | --- | --- |
| lwIP TCP/IP thread (stack, TCB, mailboxes): `hal_lwip_start` has no stop in lwIP | 4016 | ledger `lwip_tcpip_thread`, measured | kept |
| NVS storage manager and default event loop (event task stack 2304 B, its TCB, the 32-entry queue, the loop record, the NVS page objects) | 5292 | ledger `nvs_and_event_loop`, measured | freed on the last `down` |
| One more supervisor slot node (`app_slot_t` 608 B + 4 B heap header): the list grows to the peak concurrency, here usb_shell, kb_iomatrix, hostapd and the `kill` child against three at the first `free` | 612 | ledger `supervisor_app_slots` method, computed | kept (the supervisor keeps its list) |
| `/tmp/state/hostapd`, the state file hostapd publishes at init (`hostapd_init` then `env_publish`) and never unlinks: one tmpfs chunk, `sizeof(tmpfs_chunk_t)` 2044 B on the 32-bit target (`tmpfs_store.h`: a 4 B pointer + `TMPFS_CHUNK_DATA` 2040 B, which subtracts 8 B for a 64-bit pointer; the file is at most `HOSTAPD_STATE_MAX` 384 B, so one chunk) + 4 B heap header; the inodes are static (`vfs_tmp.c`) | 2048 | computed from the code, same method as the slot row | kept: ADR 044 state files are published for `cat` and the readers (Network panel, `hostapd_cli status`) and are rewritten in place; the file exists from the first start and the next start reuses its chunk, so it is a one-time cost |
| Unattributed remainder: radio-library blocks on the AP path, and anything else, with no owner nameable without a heap trace | 812 | **residual**: 12780 minus the four rows above; not proven to be radio-library memory | kept |
| **Sum** | **12780** | 4016 + 5292 + 612 + 2048 + 812 | |

- The 2048 B and the 812 B are different in kind: the first is a nameable holder read from the code, the second is only what is left once the named holders are subtracted, so the sum fits the measurement by construction and the table proves nothing about those 812 B. On this path `drv_wifi.c`, `wifi_netif.c`, `wifi_ap_netif.c` and `netdev.c` allocate nothing that outlives a call (the registry, the netifs and the AP state are static; the scan buffers are freed before return), so the kernel side holds none of the 812 B. The STA-only ledger already carries 2096 to 2140 B of the same kind (`residue.open_remainder`); the AP path adds about 720 B to it. A heap trace per step stays the only way to name the remainder, and is not part of this cycle.
- `ifconfig wlan0 down` on main returns about 28 KB because it releases the driver (`esp_wifi_deinit`, 26644 B per bring-up). The residue above is what the driver release never touched: the services `hal_wifi_init()` started for itself.
- What was freed: `hal_wifi_deinit()` now also stops those two services (`wifi_shared_down`, `arch/xtensa_esp32s3/hal/wifi_shared.h`), and `hal_wifi_init()` starts them again (`wifi_shared_up`); a failed `esp_wifi_init`, `esp_wifi_set_storage` or `esp_wifi_set_mode` undoes what that init started. The driver's own release rule is unchanged: `radio_needed_locked()` (an open raw descriptor, a soft-AP not down, a pinned radio, or a holder of an interface that is not administratively down) keeps the radio, so nothing is freed while another interface uses it. A loop that already existed (Ethernet created it first) is left in place. The lwIP TCP/IP thread is not stopped, so open sockets are untouched. The default event loop handler of `hal_wifi.c` is unregistered with the loop and registered again by the next `hal_wifi_set_event_cb` (`wifi_netif_attach` calls it on every bring-up).
- Restated criterion (AC34 of NET-SVC-01): internal `free` stable from the end of the first start/kill cycle, residue of that cycle at most 4016 + 612 + 2048 + 812 = 7488 B. The largest block fell from 116736 to 73728 B in the same run: the TCP/IP thread stack, the slot node and the radio libraries' blocks are carved from the middle of the heap, and the largest-block figure is not claimed by the restated criterion. The board run measures both numbers.
- Host test: `tests/host/test_drv_wifi.c`, the `test_shared_*` cases (up/down/up, a second up or down, a down that never came up, a loop someone else made, a failed loop, a failed NVS, the event handler registered once and unregistered with a loop this init made), each counting a stop of something already stopped as a double free. The existing cases of the same suite cover the holders: `test_a_station_user_keeps_the_radio_while_the_ap_owner_leaves_and_the_reverse`, `test_an_open_raw_descriptor_holds_the_radio`, `test_three_bring_up_and_release_cycles_balance_and_a_call_after_a_release_works`. `tools/dbt/tests/test_net_svc_01b_residue.py` ties the table above to the ledger rows and to the code.
- `boards/**` is out of this spec's scope, so the ledger row `nvs_and_event_loop` still reads "permanent"; the orchestrator moves it to a freed row with the board run.

### AC3: board scripts
`net_svc_ac32_tembed.yaml` names the interface (`ifup -n -i /data/network/interfaces ap0`, expecting `set address`) and runs `web_hello` in three phases of at least 180, 240 and 280 s (every interface, `-p ap0:8080`, every interface) with a `kill web_hello` between them. `net_svc_ac32_peer.yaml` waits 190 s between its `:80` and `:8080` fetches of the access point, and 240 s after `iw reconnect`, so that with its worst-case `wait_prompt` and `iw join` delays (60 s each) every fetch still lands in its phase; the scripts' comments say the orchestrator starts the peer once the T-Embed has run its first `run -b web_hello`. Both go through the `dbt shell script` parser (`tools/dbt/tests/test_net_svc_01b_residue.py`).

### AC4: the four commands without an exit status (point 5)
Evidence: `.harness/rec/nsvc/nsvc-ac31-peer-3.log`, `nsvc-ac32-peer-1.log`, `nsvc-ac32-peer-3.log` (`iw join --temp`), `nsvc-ac32-tembed-1.log`, `nsvc-ac32-tembed-3.log` (`echo dhcp-range=… >> /data/dnsmasq/dnsmasq.conf`). Each shows `[exit None]`, which `tools/dbt/shell.py` prints when the sentinel line `^__DBT_<nonce>:<status>` never matched inside the step's timeout (`Session.run`).
- `iw join --temp`: the three transcripts hold the ESP-IDF `wifi:` log lines of the association (`state: assoc -> run`, `connected with …`, `AP's beacon interval`), which the board writes to the same console while `iw` exits. The step that follows used the address, so the command ran. The log lines are whole; the sentinel line is not there.
- `echo dhcp-range=… >> file`: in both runs the transcript has the two steps around it with `[exit 0]`; the file holds the line (`dnsmasq --test`, `/tmp/state/dnsmasq`). `echo` is a builtin, no child, no loader line in `klog`. The same command succeeded in run 2. The wifi_daemon was running on the T-Embed and emitting IDF logs.
- What the logs can and cannot show: the transcripts keep the cleaned output only (`clean_output` drops every line containing `__DBT_`), not the raw bytes, so a dropped sentinel and a sentinel split by an interleaved log line (the regex wants it whole at the start of a line) look the same. Console bytes were therefore not shown to be dropped, and not shown to be kept. Both cases coincide with asynchronous console output from the radio stack; none of the 40-odd other steps of the same runs lost a status.
- Cover: neither MAIN-FIX-02's CDC transmit fix nor LINUX-01's relay fix is in this tree, so neither could be checked against these logs. A CDC transmit fix would cover a board-to-host byte loss; LINUX-01's relay covers the stderr route of a child and not the sentinel of a builtin. Treat the finding as open for its own ticket: reproduce with `dbt shell script` keeping the raw bytes of each timed-out step (a `--raw` transcript), on a T-Embed with `wifi_daemon` running, 20 repetitions of the `echo … >> file` line and of `iw join --temp`, and compare with the same loop with the wifi_daemon stopped. Nothing is fixed here.

### Also done
`apps/system/bin/free/free.c`: the `consumed by` block (about 150 bytes) was formatted into a 128-byte buffer and written with the length `snprintf` returned, so it wrote bytes past the text on every `free`. The buffer is 192 bytes.

## Board measurement (orchestrator, 2026-12-23), CardPuter, tree 3b18453a, open test AP
| Point | Internal free | Largest block |
| --- | --- | --- |
| Before any WiFi | 174768 | 116736 |
| After the first hostapd start/kill cycle | 166852 | 73728 |
| After five more cycles (`ENABLED` checked) | 166848 | 73728 |
- `net_svc_ac34_killloop.yaml` 96/96 (174760 → 166840), smoke 8/8 ×3 twice.
- **Residue 7916 B, against 12780 B before this change.** Stable: 4 B over five cycles. It is 428 B above the itemised 7488 B, so the "unattributed" row is 1240 B, not 812 B. Accepted: criterion AC34 is met as "stable from the end of the first cycle"; the itemised bound becomes 8 KiB.
- **Not solved: the largest block falls by 43 KB and stays there.** Something allocated during the first start sits in the middle of the free region; the lwIP thread stack is the first suspect, not proven. For launching a large app this costs more than the residue itself. Follow-up, outside this spec.
- Open: AC32 on both boards, on a tree that holds LINUX-01; the Guition cold boot; the owner's AC35 session.

## Board runs round 2 (orchestrator, 2026-12-23)
Kernel and sysbin flashed from `8dabf07f` (LINUX-01 and MAIN-FIX-02 merged, kernel ABI 19, `DuneOS 0.19.0`) on the CardPuter (3-2) and the T-Embed (3-4), with the two uncommitted profiles of round 1. One flash per board. Open test networks only; no app came from the SD card and nothing was written to it. The boots are `reboot`s from the shell, not power cycles.

| Script | Board | Pass | Figures |
| --- | --- | --- | --- |
| `smoke.yaml` | CardPuter | 3/3 (8/8) | boot-stack free 1160 / 1080 / 1032 B of 5632 (floor 844), no `previous reset:` |
| `smoke.yaml` | T-Embed | 3/3 (8/8) | boot-stack free 1032 / 1016 / 1080 B of 5632, no `previous reset:` |
| AC30 `_server` / `_client` | T-Embed / CardPuter | 1/1 (9/9, 6/6) | second `web_hello` prints `EADDRINUSE`; the page is fetched from the T-Embed's wlan0 |
| AC31 `_ap` / `_peer` / `_after` | CardPuter / T-Embed / CardPuter | 1/1 (14/14, 8/8, 19/19) | the SSID is absent from a scan during `disable`, present after `enable`, absent after `stop` |
| AC32 `_tembed` | T-Embed | 3/3 (52/52) | see below |
| AC32 `_peer` | CardPuter | 3/3 (14/14) | see below |
| Exit status of `iw join --temp` ×5 and `echo … >> /data/…` ×10 | T-Embed, AP on the CardPuter | 37/37 | no status lost, 10 lines in the file |
| Same | CardPuter, AP on the T-Embed | 37/37 | no status lost, 10 lines in the file |

No run had a canary, watchpoint, task-watchdog, panic or `previous reset:` line, and no board rebooted on its own.

**AC32, point by point (three runs, identical):**
- Point 2: `ifup -n -i <file> ap0` prints the plan and `dnsmasq --test` prints `syntax check OK.`
- Point 3: `ifconfig` lists `wlan0` and `ap0` with their addresses and ends with `default via <lan gateway> dev wlan0`, which the script does not check. `networking` is gone from `ps`, hostapd is `ENABLED`, dnsmasq is `applied`.
- Point 4: the CardPuter gets 192.168.5.2 and fetches the page from `192.168.5.1:80`, then from `192.168.5.1:8080`.
- Point 5, first half: back on its known network, the CardPuter fetches the page from the T-Embed's wlan0.
- **Point 5, second half, not met.** `wget -O - http://<T-Embed wlan0>:8080/` exits 1 and its message now reaches the console, but the message is `wget: EIO`, not `wget: connection refused`. The script passes because it checks the status only.
  - Cause, read from the code and not traced on the board: lwIP reports a refused connection as `ERR_RST`, which `err_to_errno()` turns into `ECONNRESET`, where Linux gives `ECONNREFUSED`. `connect_within()` (`sdk/net/httpc.c`) passes it on, and `net_errname()` (`sdk/net/errname.c`) has no `ECONNRESET` row and answers `EIO`.
  - It is a product defect. It was invisible in round 1 because fd 2 did not reach the console. Not fixed here. The fix belongs in `connect_within()`, where a reset during connect is a refusal, with the missing `ECONNRESET` row, a host test and an `expect` in the board script.
- Point 6: after `ifdown wlan0`, `klog` shows `disconnected` and no reconnection until `ifup wlan0` and `iw reconnect` 30 s later, which give the address back.
- Point 7, station drops during scans: not measured. The T-Embed did not scan while the CardPuter was associated.

**Lost exit statuses (point 5 of this spec's scope).** Not reproduced. Over all the scripts of this round, 0 of 256 commands lost its end marker, among them 15 `iw join --temp` and 66 `echo … >>`. Round 1 lost it on 3 joins and 2 appends in six AC31/AC32 runs. The tree now holds MAIN-FIX-02 (CDC transmit) and LINUX-01 (relay and one write per line); these runs do not say which of them removed it. A loss that is only rarer cannot be excluded.

**`free` on the CardPuter (AC31), internal free / largest block:**

| Point | Round 1 | Round 2 |
| --- | --- | --- |
| Idle | 174772 / 116736 | 173888 / 112640 |
| hostapd and web_hello running | 126368 / 67584 | 119920 / 61440 |
| One station after one page | 124960 / 67584 | 118528 / 60416 |

The 6.4 KB drop of the last two rows is mostly the measuring command. `klog` shows the 5552 B stack of `free` in the kernel heap, where round 1 had a 4656 B stack in the arena: 1568 B less of the arena is free at idle, so the stack no longer fits beside hostapd and web_hello. The idle row is the cost of the merge itself, 884 B.

**Open:** the `connection refused` message above; point 7; the Guition cold boot; the owner's AC35 session. AC33 and AC34 were not re-run on this tree.

## Orchestrator ruling after round 2 (2026-12-23) — changes requested
1. **A refused connection must read as refused.** `wget` prints `wget: EIO`: lwIP reports a refusal as `ECONNRESET` and `sdk/net/errname.c` has no row for it. On Linux `connect()` fails with `ECONNREFUSED`. Correct it where the wrong value is born: the kernel's socket layer returns `ECONNREFUSED` when a connect in progress is answered by a reset, blocking and non-blocking (`SO_ERROR`) alike, so every app gets it, not `wget` alone; a reset of an established connection stays `ECONNRESET`. Host tests for both. Then `errname.c` gets the rows it lacks among the errnos the socket layer can return, and `wget: can't connect to remote host (IP): Connection refused` is what BusyBox prints: match it. `net_svc_ac32_peer.yaml` expects the text.
2. The usage lines and error texts of the other NET-SVC-01 bins: check that none falls back to a bare errno name where BusyBox or the original tool prints a sentence.
3. `free` with hostapd and web_hello running reads 6.4 KB lower than in round 1 because `free`'s own stack no longer fits in the arena: say from the code what grew in the arena since round 1 (LINUX-01's argument handling in the daemons, their stack sizes) and trim what is oversized, from the measured stack peaks of the round 2 logs.
No board in this cycle.

### Ruling round 2 (Builder)
**1. Refusal.** `vfs_socket.c` keeps the handles whose connect is in progress (16 slots, set when a connect answers `EINPROGRESS`, cleared at `close`, at the completion of the blocking path, and when `SO_ERROR` reports an error or the peer name answers). `connect_error()` turns lwIP's `ECONNRESET` into `ECONNREFUSED` for such a handle, in `duneos_sock_connect` (blocking) and in `duneos_sock_getsockopt(SO_ERROR)` (non-blocking, every app); a handle that connected stays `ECONNRESET`. Host tests (`test_vfs_socket.c`): `test_a_reset_during_a_blocking_connect_is_a_refusal`, `test_a_reset_during_a_nonblocking_connect_reads_as_refused_in_so_error`, `test_a_reset_of_an_established_connection_stays_a_reset`. `sdk/net/errname.c` gains the missing socket-layer errnos (`ECONNRESET`, `ECONNABORTED`, `ENOTCONN`, `EISCONN`, `EINPROGRESS`, `EALREADY`, `EINTR`, `EPIPE`, `EBADF`, `EMFILE`, `ENFILE`, `ENOBUFS`, `ENOTSOCK`, `EMSGSIZE`, `EPROTONOSUPPORT`, `EOPNOTSUPP`, `EDESTADDRREQ`, `ENETRESET`, `EHOSTDOWN`, `EPROTOTYPE`, `ENOPROTOOPT`, `EDOM`, `ENXIO`). The libc sentences are in the new `sdk/net/errtext.c` (`net_errtext()`), linked only by the tools that print a sentence (wget, ifup, ifdown, networking), so the daemons that only publish a name do not carry the text. `wget` prints `wget: can't connect to remote host (<host>): Connection refused` for a refused, unreachable or down network (`<host>` is the URL's host as written: the address of a numeric URL; BusyBox prints the resolved address, so a URL with a name differs there), and `wget: <libc text>` for any other errno; `test_wget.c` covers it. `net_svc_ac32_peer.yaml` expects the text on its last `wget` (regex, same parser as before; the placeholder is substituted by the orchestrator as for the command).
**2. Other bins.** The usage lines and the option errors of ifup, ifdown, hostapd_cli, hostapd, dnsmasq, networking and web_hello are sentences already (`usage: ...`, `invalid option -- 'x'`, `hostapd_cli: hostapd not running`). The two bare names were in `ifupdown.c`: `ifup: ap0: set address failed (EPERM)` and `cannot read the interfaces file (ENOENT)`; they now read `set address failed: Operation not permitted` and `cannot read the interfaces file: No such file or directory`. The names kept as state-file values (`error=EPERM` of hostapd and dnsmasq, ADR 044) stay names: they are data for readers, not messages. Docs: `docs/dev/reference/wget.md`, `interfaces.md`, `CHANGELOG.md`.
**3. Arena since round 1.** Measured: `ps` prints each app's stack high-water mark (STACK use/rsv). T-Embed, hostapd and web_hello running, use/rsv in bytes:

| App | Round 1 (ABI 18, 3 runs) | Round 2 (ABI 19, 3 runs) | dbt computed, now | Bytes saved |
| --- | --- | --- | --- | --- |
| web_hello | 2208 / 6144 | 2240-2480 / 6144 | 5760 | 384 |
| dnsmasq | 4176 / 7152 | 4176-4240 / 7152 | 7152 | 0 |
| hostapd | 4104 / 8192 | 4104 / 8192 | 8032 | 160 |
| ps | 2144 / 5568 | 3216 / 6528 | 6528 | 0 |
| wget (no run in the logs) | | | 5360 | 784 |

The CardPuter logs of these folders hold no `ps` with these apps (no `free`, `networking`, `dnsmasq` or `hostapd` line), so the table is the T-Embed's.

What grew in the arena between the rounds, from the same lines: the data pools (web_hello 2928 to 3024 B, dnsmasq 1424 to 1544, hostapd 3732 to 3864, ps 144 to 292) and the stacks of the command that measures (`ps` 5568 to 6528 B, `free` 4656 to 5552 B: LINUX-01's argument handling, `char ab[DUNEOS_EXEC_ARGS_BUF_SIZE]` of 512 B, `argv[4]`, a `duneos_opts_t`, on top of its 192 B `b`). The daemons' own peaks barely moved (web_hello +32 to +272 B, dnsmasq +0 to +64 B, hostapd +0), so the daemons' stack sizes did not grow; the 5552 B `free` stack no longer fits in the arena beside hostapd and web_hello and goes to the kernel heap.

Trimmed: the manual `stack_size` floors of `hostapd` (8192), `web_hello` (6144) and `wget` (6144) are removed, so dbt's computed size (8032, 5760 and 5360 B) applies, never below it: 1328 B in all, 544 B of it resident with hostapd and web_hello running. The `dnsmasq` floor (6144) was already below dbt's 7152 B and had no effect; it is removed as dead. `networking`, `ifup` and `ifdown` keep their 6144 B: dbt cannot size them (`parse_text` recurses) and the manual figure is their only one.

Not trimmed, owner decision: dbt's computed size is the own-code worst case plus a fixed reserve, so hostapd reserves 8032 B for a 4104 B peak and dnsmasq 7152 B for 4240 B (about 3.9 KB and 2.9 KB above peak). Going further means changing dbt's sizing rule (`stackusage.recommend`), out of this spec's scope. `free` could shed 512 B by reading its arguments into a smaller buffer, but a bin's `duneos_bin_args` contract is 512 B, so it was left.
**4. Review fixes.** The connect-in-progress slot also leaves the table at the first transfer that moves data (`xfer`), so a connect whose result the app never reads cannot fill the 16 slots; tests `test_a_closed_connect_in_progress_leaves_its_handle_clean`, `test_a_reset_after_the_connection_was_used_reads_as_a_reset`, `test_a_full_connect_table_keeps_lwips_reset_for_the_overflow` (the fake lwIP holds 20 sockets). `web_hello` prints `web_hello: bind: Address already in use` (BusyBox httpd's sentence, `net_errtext()`) for any listen failure. `wget`'s line buffer is `WG_MSG_MAX` (160 B, worst case 134), shared by `wg_run` and the test `test_the_longest_connect_line_fits_its_buffer`.

**5. Final round.** `connect_error()` no longer reads a successful `lwip_getpeername()` as connected (lwIP answers it from SYN_SENT): the slot is cleared only when the socket polls writable with no error. A second `connect()`, `recv()` or `send()` failing with `ECONNRESET` while the slot is held reads `ECONNREFUSED` once, then clears it. The fake lwIP answers getpeername during the handshake and models the writable state; tests `test_a_so_error_of_zero_during_the_handshake_keeps_the_refusal`, `test_a_second_connect_or_a_transfer_after_a_refusal_is_refused_too`. `web_hello` prefixes `bind:` only for EADDRINUSE, EADDRNOTAVAIL and EACCES (`httpd_listen_on` does not say which call failed).

## Board runs round 3 (orchestrator, 2026-12-23)
Kernel and sysbin flashed from `2c56895f` (factory/linux-01 `920340bb` merged, so MAIN-FIX-02 and WDT-LS-01 are in; `DuneOS 0.19.0`, ABI 19) on the CardPuter and the T-Embed, with the two uncommitted profiles of the earlier rounds. One flash per board. Open test networks only; nothing read from or written to an SD card. The boots are `reboot`s from the shell, not power cycles. Before the flash: 4350 pytest cases passed, 16 skipped, and the host suite passed.

| Script | Board | Pass | Figures |
| --- | --- | --- | --- |
| `smoke.yaml` | CardPuter | 3/3 (8/8) | boot-stack free 1144 / 1080 / 1016 B of 5632 (floor 844), no `previous reset:` |
| `smoke.yaml` | T-Embed | 3/3 (8/8) | boot-stack free 1128 / 1096 / 1096 B of 5632, no `previous reset:` |
| AC30 `_server` | T-Embed | 8/9, then 9/9 with the corrected script | see "Script correction" |
| AC30 `_client` | CardPuter | 1/1 (6/6) | page fetched from the T-Embed's wlan0 |
| AC31 `_ap` / `_peer` / `_after` | CardPuter / T-Embed / CardPuter | 1/1 (14/14, 8/8, 19/19) | the extra scans during `disable` and after `stop` were not repeated |
| AC32 `_tembed` | T-Embed | 3/3 (52/52) | |
| AC32 `_peer` | CardPuter | 3/3 (14/14) | |
| AC33 `_order` | CardPuter | 1/1 (19/19) | 192.168.4.1 before `ifup ap0`, 192.168.5.1 after; no T-Embed join in this run |
| AC34 `_killloop` | CardPuter | 1/1 (96/96) | see below |
| AC32 point 7 (steps outside the checked-in scripts) | both | station kept, 3 scans of 3 | see below |

No transcript has a canary, watchpoint, task-watchdog, panic or `previous reset:` line, and no command lost its exit status, the five `iw join --temp` included. The transcripts of the first AC32 pass were overwritten by the wrapper; its result lines were kept.

**Refused connection (ruling round 2, point 1): met.** In each of the three runs the CardPuter's last command prints `wget: can't connect to remote host (<T-Embed wlan0>): Connection refused` and exits 1. This is the blocking path of a real refusal; `SO_ERROR` on a non-blocking socket has only its host test.

**Script correction.** `net_svc_ac30_server.yaml` looked for `EADDRINUSE`, and the board printed `web_hello: bind: Address already in use` with exit 1. That is the sentence ruling round 2 asked for, so the script was wrong and now expects it. AC30 of NET-SVC-01 still says "names `EADDRINUSE`": read it as this sentence. A second attempt also failed, on two other steps, because it was started without the reboot the script needs (`wifi_daemon` and `web_hello` were still running); after a reboot it passed 9/9.

**AC32 point 7: the station does not drop.** The CardPuter was associated to the T-Embed's access point, the T-Embed also being a station on its own network. `iw scan > /dev/null` ran three times on the T-Embed, each during a 15-packet ping from the CardPuter to 192.168.5.1.

| Scan | Command | Ping | Station after |
| --- | --- | --- | --- |
| 1 | exit 0, 5.7 s with the console session | 13 of 15 | 192.168.5.2, listed by `all_sta` |
| 2 | exit 0, 5.8 s | 13 of 15 | same |
| 3 | exit 0, 5.9 s | 13 of 15 | same |

The T-Embed's `klog` shows the three scans with results. The CardPuter's shows one `disconnected`, the switch to the test network before the first scan, and none after. A page still loads afterwards. A scan therefore costs the station about 2 s of traffic, not its association. One station, one distance, one channel.

**AC34 on the CardPuter** (internal free / largest block):

| Point | Round 1B (`3b18453a`) | Round 3 |
| --- | --- | --- |
| Before any WiFi | 174768 / 116736 | 173784 / 114688 |
| After the first start/kill cycle | 166852 / 73728 | 165868 / 71680 |
| After five more cycles | 166848 / 73728 | 165868 / 71680 |
| Kill loop, after its last cycle | 166840 | 165868 / 71680 |

The residue is 7916 B, the same as in round 1B and within the accepted 8 KiB, and nothing is lost per cycle. All figures are about 980 B lower because the idle board is. The largest block still falls by 43 KB and stays there.

**Services running (AC31, CardPuter): the 6.4 KB did not come back.**

| Point | Round 1 | Round 2 | Round 3 |
| --- | --- | --- | --- |
| Idle | 174772 / 116736 | 173888 / 112640 | 173808 / 114688 |
| hostapd and web_hello running | 126368 / 67584 | 119920 / 61440 | 119816 / 61440 |
| One station after one page | 124960 / 67584 | 118528 / 60416 | 118432 / 60416 |

- The 5552 B stack of `free` is still in the kernel heap. That and the 964 B lost at idle make up the 6552 B between rounds 1 and 3.
- The trim was outweighed by the text tables of the same ruling. From the `launch mem` lines, rounds 2 and 3: `web_hello` stack 6144 → 5760 B but data 3024 → 4488 B; `hostapd` stack 8192 → 8032 B but data 3864 → 4264 B. On the T-Embed `dnsmasq` data went from 1544 to 1940 B. The free arena once `web_hello` is up went from 6616 to 5240 B.
- Cause, read from the code: `web_hello` now links `sdk/net/errtext.c` (49 sentences), and the daemons carry the longer `errname.c`. An app's constant data is loaded in RAM.
- Side effect: with both services running, the stacks of `hostapd_cli` and `stop` now go to the kernel heap too, where round 2 had them in the arena.
- Not fixed here (no product change in this cycle). The candidate is a smaller table for resident programs.

**Open:** the arena regression above; the 43 KB fall of the largest block; the refusal on a non-blocking socket, on a board; the Guition cold boot; the owner's AC35 session.
