Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; the owner asked for the BALA web remote; drafted by factory-planner)
Verified: factory-run-20261221-001030
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-bala-02-web-remote.md, apps/user/bala/**, apps/user/test_bala_remote/**, sdk/net/**, sdk/ui/**, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/hal_random.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_random*.c, arch/xtensa_esp32s3/arch.cmake, arch/xtensa_esp32/**, arch/riscv32/arch.cmake, tools/dbt/rambudget.py, tools/dbt/netledger.py, tools/dbt/libc_pure.yaml, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/capability_map.py, boards/m5stack-core/ram_budget.yaml, profiles/m5stack-core-default/profile.yaml, tests/host/**, tests/board/bala-remote*.yaml, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, mkdocs.yml, project/net-ram-ledger.md, ROADMAP.md, project/roadmap/**, CHANGELOG.md, .knowledge/**, kernel/duneos_kernel/src/entropy.c, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, project/port-inventory.md
Not in scope: every bspgen-generated file (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), `dependencies.lock`, `libdune/**`, `third_party/**`, `sdkconfig.defaults`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `apps/user/ap_smoke/**`, `apps/system/bala_safe/**`, every profile other than `m5stack-core-default`, and in `apps/user/bala/` the controller, estimator, model, gains and trick-profile files (`bala_ctrl.*`, `bala_est.*`, `bala_model.*`, `bala_gains.h`, `bala_trick.c`), except where AC10 needs a source parameter.
Depends on (code may be built before they merge, by orchestrator decision 2026-12-20; only the board runs wait for NET-RAM-03): NET-RAM-03 (WiFi does not start on the M5 today: driver deferred, internal RAM tight — measured 2026-12-20), LED-02 (also edits apps/user/bala; BALA-02 adapts to it: fills `bala_led_in_t.remote`, reuses `ref_speed`/`ref_turn`), BALA-01 (merged, PR #270), NET-RAM-01 (merged, PR #273), APP-DATA-01 (merged, PR #276) (per-app data in flash or SD: the page ships through bala's `data:`) and NET-RAM-02 (orchestrator ordering: it changes `rambudget.py`, `netledger.py` and the M5 ledger, and provides `iw join --temp` for AC23 and the measured M5 station figures that decide AC18).
Delivered when: the verifier approves AC1-AC22. Before merge, the orchestrator's headless runs pass: AC23 on the M5Stack Core (`/dev/ttyUSB0`) with the T-Embed (USB 3-4) as AP and client and the CardPuter (USB 3-2) as second client, and AC25 (LEG-37 boot check of the `getentropy` kernel change) on the CardPuter, the T-Embed, the M5Stack Core and the Guition (3-1). The owner session AC24 (motors on, owner at the bench, real phone) may be pending at merge. It is recorded in ROADMAP §6 "Pending board runs", and BALA-02 is ticked `[x]` only once it passes.

# SPEC — BALA-02: a web remote for `bala`, served by the app over whatever network the board is on

## Context

- **Owner need.** Drive the M5Bala robot from a phone or PC browser: forward and back, turn; request tricks; see live status (tilt, state, battery when available); stop.
- **What BALA-01 provides** (`apps/user/bala/`).
  - Command arbitration (`bala_cmd.h`): `bala_src_t` has `BALA_SRC_LOCAL` and `BALA_SRC_REMOTE`; posts are speed/turn in −1..1 with a timestamp, plus trick requests; the freshest live source drives; a source silent for more than `BALA_CMD_TIMEOUT_MS` = 300 ms contributes 0 and aborts the trick it started, holding the heading; output goes through a slew of `BALA_CMD_SLEW_PER_S` = 10/s; the module cannot change the motors-enabled flag (a test greps its header).
  - `bala_run.h` exposes `bala_run_post(r, src, speed, turn)`, `bala_run_trick(r, id)` (no source parameter today) and `bala_run_snapshot`.
  - The control loop is a pthread that does all I2C. The main task (`bala.c:321-375`) waits in `duneos_input_select` on the input fd with a `TICK_US` timeout, then redraws the UI and writes `/tmp/bala.txt`.
  - Motors are enabled only by a person at the device: MENU, "Enable motors", then VALIDATE on a second screen (BALA-01 AC24). They start disabled on every launch, and headless mode cannot enable them.
  - `tools/dbt/tests/test_bala_board_scripts.py` refuses any board-script step that runs `bala` with an argument other than `probe`, or with `enable` next to it.
  - Manifest: permissions 877 (no NET), `heap_size: 32768`, `required_abi_version: 1`.
- **What exists for HTTP and the network.**
  - `sdk/net/httpd.c` / `<duneos/httpd.h>`: poll-driven, owned by the app's loop; GET/HEAD only (405 otherwise), request ≤ 1024 B; `HTTPD_MAX_CONNECTIONS` 2, `HTTPD_MAX_ROUTES` 8, 5 s request timeout; every response is `Connection: close`; no keep-alive, request body, WebSocket or chunked transfer, and no extra response headers; allocates nothing; binds `INADDR_ANY`; its pure part is host-tested (`tests/host/test_httpd.c`, `HTTPD_PURE_ONLY`); `httpd_poll` runs its own `select`, so an app cannot today wait on its own fds and the server's in one call.
  - The netdev layer (ADR 079, NET-CORE-01) gives `wlan0`/`ap0` and `getifaddrs` (exported, NET).
  - Owner direction for Phase 34: Linux-like. The kernel is mechanism; policy lives in daemons and config; any link works. The station link is `wifi_daemon`/`iw`. NET-SVC-01 (PROPOSED) will add `ap_daemon`, `netd`, `httpd_listen_on` and an `httpc` client. WIFI-AP-01's `ap_smoke` is interim and gets no more investment. So the remote makes no `duneos_wifi_*` call: the link is somebody else's configuration.
  - NET-RAM-02 adds radio holders and teardown, and `iw join --temp <ssid>`, an open-network join that never touches the saved-network file.
  - No entropy source is exported to apps. `symbols.c` has no `getentropy`/`getrandom`/`arc4random`; the only RNG use is `esp_fill_random` in `arch/xtensa_esp32s3/hal/lwip_start_idf.c:32`. `DUNEOS_ABI_VERSION` is 14.
  - `tcp_client` is hard-wired to example.com. No HTTP client exists.
  - A response body is a pointer into the caller's memory (`httpd_response_t.body`/`body_len`, `httpd.h:89-94`): the server has no way to send a file, so today a page must sit in RAM.
  - Battery: `battery_daemon` (resident on the M5 profile) publishes a binary `battery_info_t` snapshot at `/tmp/battery`, which `sdk/ui/ui_statusbar.c` already reads.
- **RAM: the owner's top priority.**
  - On the M5Stack Core (no PSRAM): internal free is about 63 KB at idle; the station costs an estimated 46080 B (`boards/m5stack-core/ram_budget.yaml` `network.modes.sta`, not measured; NET-RAM-02 measures it); the soft-AP leaves about 18.5 KB with a 16 KB largest block.
  - bala alone reserves a 32 KiB pool plus its image. An ET_REL app's `.rodata` sits in RAM, so a page compiled into the app would be resident RAM for its whole size. The page is therefore a file on the flash filesystem, streamed in chunks: its size costs flash, not RAM.
  - `dbt system size` (`tools/dbt/rambudget.py`) has a "NET network up" scenario driven by the profile's `network:` key (`modes`, `tcp_connections`, `sockets`, `ap_stations`). It charges the boot set plus `wifi_daemon`, not a foreground app. The ledger sections are a closed set (`netledger.SECTIONS`).
  - NET-RAM-01 rule: a network spec states its predicted cost and fills its ledger rows from a board measurement before merge.
- **Transport decision: short HTTP GET polling at 10 Hz, one request per period.**
  - WebSocket would need the upgrade handshake (SHA-1, base64), a frame parser and a held connection: new resident code, and a server mode the SDK does not have. SSE would hold one of the two connection slots for good, and commands would still need separate requests.
  - Polling fits the server unchanged. Each command request is also the deadman heartbeat, and a connection exists only for the few ms of a request. 10 Hz against the 300 ms arbitration timeout tolerates two lost requests before the robot stands still.
- **Predicted internal-RAM cost** (NET-RAM-01 rule; replaced by AC20's measurement):
  - App side, resident whenever bala runs: about 6 KiB (`httpd_t` ≈ 2.2 KiB plus one per-connection file-send buffer; remote code and `.rodata` ≈ 3 KiB). The page itself costs 0 B of RAM: it is read from flash as it is sent.
  - Kernel side: one listening TCP socket ≈ 512 B; up to 2 short-lived connections, each ≤ 6144 B; TIME_WAIT control blocks left by server-side closes (measured in AC20); `in_flight` while traffic flows (25600 B, computed upper bound).
- **Lessons that apply.** A loop waits through `select` with errors handled, never a raw `select(...) <= 0` (TWDT-01). With WiFi up, `/tmp` keeps a file's first chunk, so `/tmp/bala.txt` stays fixed-width and is updated in place (ADR 034 addendum). A pytest never reads a build artefact (LEG-38). A kernel export bumps the ABI, and a change to what a board links is run on that board before `main` (LEG-37). Opening the CP2104 port resets the M5, so an M5 board script is one session. In `tests/host/Makefile`, a test added to `TESTS` after the `all:` rule is not built by `all` (prerequisites are expanded when the rule is read): add new suites before it.

## Scope

1. **SDK — server integration** (`sdk/net/httpd.c`).
   - An app can put the server's sockets into its own `fd_set` and service the ready ones without a second wait. `httpd_poll` is unchanged.
   - **File responses.** A handler (or a static-file route) can answer with a file path instead of a memory body. The server opens it, sends `Content-Length` from `fstat`, and streams it in chunks through one fixed buffer per connection (`HTTPD_FILE_CHUNK`, 512 B default), interleaved with the other connections' service, so a large file never blocks the loop or needs RAM of its size. The fd is closed when the response ends, on error and on timeout. The content type comes from the extension (`.html`, `.js`, `.css`, `.svg`, `.json`, `.png`) or the handler. Any SDK app can serve assets this way.
2. **SDK — drive-remote protocol** (`sdk/net/drive_remote.c`, `<duneos/drive_remote.h>`). A pure unit, not bala-specific: command query parsing; per-session token generation from caller-supplied bytes, and checking; the driver lease; sequence ordering; bad-token lockout; action-name lookup. No socket, allocation, I/O or writable static; the caller owns the state.
3. **SDK — the remote page** (`sdk/net/www/drive_remote.html`, plus a `.js`/`.css` split if the Builder prefers). Static HTML+JS, generic for any wheeled app: a drive pad (vertical = speed, horizontal = turn) and a Stop button; up to 8 action buttons whose names the app lists; status fields; the token read from its own URL. It loads nothing external. It is an SDK asset shipped through APP-DATA-01: bala declares `data: [{src: $SDK/net/www/drive_remote.html}]`, so it lands at `/share/bala/drive_remote.html` in the M5's `sysbin` (no SD card) or under `/sd/share/bala/` on an SD profile, and bala finds it with `DUNEOS_SHARE_PATH`. It is served with the file responses of Scope 1. No byte of it is compiled into an app. There is no size cap beyond the sysbin block budget that `dbt system size` already checks; it should stay readable and quick to load on a phone.
4. **SDK — a minimal HTTP/1.0 GET client** (`sdk/net/httpc.c`, `<duneos/httpc.h>`), with the interface NET-SVC-01 Scope 5 describes (Q9).
5. **Kernel — `getentropy(buf, len)`** (Q1). An export through a new HAL seam `hal_random.h`, with the ESP-IDF implementation under `arch/`. ABI 14 → 15.
6. **`apps/user/bala/`.** The bala-specific glue: the remote state machine (off, waiting for network, listening, driver connected); the routes `/`, `/c` (command + status), `/s` (status only), `/a` (action list); the trick-name map; the status JSON formatter; the URL/token screen row and the "Remote on/off" menu item; config keys `remote` and `remote_port`; the `--remote [--port <n>]` flag; telemetry fields. The remote is served from the main task only. It uses `BALA_SRC_REMOTE` and has no way to enable or disable the motors.
7. **`apps/user/test_bala_remote/`.** A side-loaded, browser-less test client for the peer boards. It speaks the protocol, measures latency, and has no enable verb.
8. **RAM.** Ledger rows for the remote in `boards/m5stack-core/ram_budget.yaml` (Q6); a gating `dbt system size` scenario with bala and the network up; profile `m5stack-core-default` declares its network use.
9. **Tests**: the host suites and pytest listed in the criteria, the updated board-script safety test, and two board scripts (M5, peer).
10. **Docs**: `docs/user/bala.md` "Drive from a phone or a PC"; `docs/dev/sdk/http-server.md` (shared wait, drive-remote unit, page, client); `docs/dev/posix-conformance.md` (`getentropy`); `mkdocs.yml`; ROADMAP row and §6; CHANGELOG; `project/net-ram-ledger.md` regenerated table.
11. **Builder rules.** Never `git commit --amend`; commit (or `git add`) before any test that reads the index; `git submodule update --init` if needed. `docs/` is product docs (no ticket IDs). No sound: never touch GPIO25. No automated step ever enables the motors, and you never run a motor-on command on a board. No test reads or writes `/data/wifi/known.yaml` or `/etc/wifi/known.yaml` or uses a WiFi password; board scripts use open networks only. No region lock on the radio. Scratch worktrees only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`. Never hand-edit a generated file.

## Acceptance criteria

### SDK
- [ ] AC1 — **Shared wait.**
  - `<duneos/httpd.h>` declares the two calls of Scope 1 (names are the Builder's): one adds the listener and every open connection to a caller `fd_set` and raises a max-fd; one services, given that set after the caller's `select`, the sockets marked ready. It accepts, reads and answers, drops timed-out connections, never waits, and returns the number of requests answered or −errno.
  - File responses: a host test serves a 20000 B file and a 0 B file through the shared-wait path and `httpd_poll`; the bytes received equal the file, `Content-Length` matches, the server's RAM is unchanged (static `httpd_t` only, no allocation: the test's malloc hook counts 0), two clients downloading the 20000 B file at once both complete, a missing file gives 404, and the fd count after each case equals the count before.
  - Verified by a host test (`tests/host/test_httpd_sock.c`, or a new section of `test_httpd`). It compiles the shipped socket part against the host's sockets over 127.0.0.1; if that cannot compile, a stub socket layer under `tests/host/stubs/` stands in. It shows that a GET answered through the shared-wait path gives the same bytes as through `httpd_poll`; with nothing ready the service call returns 0 and does not block (under 5 ms); the existing `test_httpd` cases pass unchanged.
- [ ] AC2 — **Drive-remote unit.** `make -C tests/host test_drive_remote && tests/host/test_drive_remote` exits 0, on the shipped source. Each item is a named case:
  - (a) Parse. `s=0.5&t=-0.25&q=7&c=ab12` gives speed 0.5, turn −0.25, seq 7, client `ab12`. Each of these gives 400 and nothing to post: a missing `s`, `t`, `q` or `c`; a value outside −1..1, or `nan`, `inf`, an empty value or trailing characters; a client id that is not 1-16 of `[0-9A-Za-z]`.
  - (b) Token. Generation from 8 caller-supplied bytes gives 8 symbols of a documented 32-symbol alphabet with no `0 O 1 I L`. Known answer: bytes `00 01 … 07` give a fixed string written in the test; each symbol is reachable. A missing or wrong `k` gives 403.
  - (c) Lockout. 5 bad tokens within 10 s make every request, including one with the right token, answer 429 for the next 10 s (fake clock). After that the right token is accepted.
  - (d) Lease. Client A's first valid command makes A the driver. Client B's valid command within 2000 ms of A's last command answers 409 and posts nothing. After 2000 ms without a command from A, B becomes the driver. A status-only request does not renew the lease.
  - (e) Sequence. A driver command whose seq is ≤ the last accepted one answers 200 and posts nothing. A new lease accepts any seq.
  - (f) Actions. A known action name is reported to the caller exactly once; an unknown one gives 400.
  - (g) End. The end-of-session call returns a zero post and clears the lease.
  - `tools/dbt/tests/test_sdk_drive_remote.py` checks that `drive_remote.c` has no `malloc`/`calloc`/`realloc`/`free`, no non-const file-scope `static`, and no socket, `fcntl.h`, `unistd.h` or `stdio.h` include.
- [ ] AC3 — **Page.** `tools/dbt/tests/test_remote_page.py`, reading the git index: no app source embeds the page (no `drive_remote.html` content or `<html` string in `apps/**` or `sdk/**/*.c`); bala's manifest declares the page in `data:` and bala resolves it with `DUNEOS_SHARE_PATH` (APP-DATA-01); the page contains no `http://` or `https://` URL, no `<script src`, no `<link`, no `<img`; it registers `pointerup`, `pointercancel`, `blur`, `visibilitychange` and `pagehide` handlers, each of which sends a zero command; it reads the token from its own URL and never stores it (`localStorage`, `sessionStorage`, `document.cookie` absent).
  - Documented behaviour, checked in AC24: while a control is held, it sends `/c` every 100 ms, never more than one request in flight, and abandons a request after 250 ms; on release it sends one zero command; while idle it polls `/s` every 500 ms; after a failed or abandoned request it shows "link lost" and holds the command at zero until the control is released.
- [ ] AC4 — **HTTP client** (Q9). `test_httpc` exits 0 on the pure part, checking: URL parse (host, port, path; a bad URL gives `-EINVAL`); request format (HTTP/1.0 GET, Host); status-line parse; a `Content-Length` body delivered whole to the callback across split reads; a body cut short gives `-EIO`; the total timeout gives `-ETIMEDOUT`.

### Kernel
- [ ] AC5 — **`getentropy`** (Q1).
  - It is exported with no permission bit. `<duneos/hal_random.h>` declares the HAL fill call, and the ESP-IDF implementation lives under `arch/`. `git grep -n 'esp_' -- kernel/duneos_kernel/src` finds no new hit.
  - A host test of the kernel wrapper over a fake HAL checks: len 0 → 0; len 256 → 0, and the buffer is filled by the fake; len 257 → −1 / `EINVAL`; a buffer outside the caller's writable memory → −1 / `EFAULT` (the existing pointer check).
  - `DUNEOS_ABI_VERSION` goes 14 → 15 (or the next free value if another merged change took 15). bala's `required_abi_version` is raised to it.
  - `symcheck` resolves `getentropy` for bala. `docs/dev/posix-conformance.md` lists it.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-core, m5stack-cardputer, lilygo-t-embed-cc1101 and guition-jc4880p443c.

### bala
- [ ] AC6 — **Manifest and build.** Permissions 893 (877 | NET). `requires` stays `{imu: true}`. `sources` gain `httpd.c` and `drive_remote.c` (the page is not a source: it is a flash file, AC3). `python3 tools/dbt.py build` of bala for m5stack-core passes with no warning and no unresolved symbol.
- [ ] AC7 — **Link-agnostic.**
  - `git grep -nE 'duneos_wifi_|duneos/wifi\.h' -- apps/user/bala` is empty. A pytest asserts it from the index. The server listens on all interfaces.
  - A pure function, host-tested in `test_bala_remote`, turns a `getifaddrs` list into the URLs to show: `lo` 127.0.0.1 + `wlan0` 192.168.1.23 + `ap0` 192.168.4.1 gives `http://192.168.1.23/?k=<t>` then `http://192.168.4.1/?k=<t>`; with port 8080, both carry `:8080`; no non-loopback IPv4 address gives the "waiting for network" state.
- [ ] AC8 — **Start, stop, config** (`test_bala_remote`, `test_bala_conf`).
  - The remote is off at every launch, unless `--remote` is given or `bala.conf` has `remote = 1`. The menu item "Remote on/off" toggles it.
  - `remote_port` is 1..65535, default 80. Out of range is rejected and the default kept; the value round-trips.
  - The state machine (off → wait → listen → drive, and back), checked with a fake clock and a fake listen result: a listen error shows `remote: <errno name>` and is retried every 2 s while enabled; `EADDRINUSE` shows `remote: port <n> in use`; losing every address goes back to wait and closes the listener.
- [ ] AC9 — **Main task only.** The server is serviced from the main loop's existing wait: one `duneos_input_select` over the input fd plus the AC1 fds, with the same `TICK_US` bound as today. A pytest on the index finds none of `httpd_`, `socket`, `accept`, `recv`, `send`, `select`, `getifaddrs` in the control-thread source (`bala_run.c`).
- [ ] AC10 — **Command path.**
  - The remote posts only through `bala_run_post(…, BALA_SRC_REMOTE, …)`, and requests tricks through a remote-source path. `bala_run_trick` gains the source, or a remote variant; local behaviour is unchanged and `test_bala_cmd` still passes.
  - A pytest on the index finds none of `set_enabled`, `motors_enabled`, `wheel_test` in the remote's source files.
  - bala registers exactly the routes `/`, `/c`, `/s`, `/a`: a pytest reads the `httpd_route` calls.
  - The trick names map one to one onto BALA-01 AC15's set: `r90`, `l90`, `r180`, `l180`, `spin`, `fwd`, `back` (host-tested). A refused trick's reason code appears in the status `why` field.
- [ ] AC11 — **Deadman** (host).
  - (a) `test_bala_sim` gains scenario S10, run on the shipped controller, `bala_cmd` and remote glue with a fake clock: in RUN, the remote posts speed 0.5 at 10 Hz for 3 s, then goes silent; the robot stays in RUN (no FALLEN or FAULT) with |lean| < 5°; its speed is within 10% of 0 within 3 s of the last post; the motors-enabled flag stays true throughout.
  - (b) In `test_bala_remote`, a trick started from the remote is aborted with the heading held once the remote is silent for more than 300 ms.
  - (c) Each of these posts one zero command from `BALA_SRC_REMOTE` in the same main-loop iteration and logs one `bala: remote off (<reason>)`: remote toggled off; stop or SIGTERM; listen error; the end of every address.
  - (d) A driver lease that expires logs one `bala: remote driver lost` and posts zero.
- [ ] AC12 — **Token.** A new token is drawn through `getentropy` each time the remote starts. If `getentropy` fails, the remote stays off with `remote: no entropy`. The token appears on the screen with the URL, and once on stdout as `bala: remote http://<addr>[:<port>]/?k=<token>`. `test_bala_remote` captures the stubbed klog and the telemetry formatter's output for a full session and finds the token in neither. The telemetry format has no token field.
- [ ] AC13 — **Status format.** A pure formatter (`test_bala_remote`) writes one JSON object with exactly these keys: `mode` (CALIB|IDLE|ARMING|RUN|FALLEN|FAULT); `motors` (0|1); `tilt`, `trim`, `heading` (degrees, 1 decimal); `speed`, `turn` (applied, 2 decimals); `trick` (running name or ""); `why` (last refusal, or ""); `bat` (percent, or `null` when `/tmp/battery` is absent or invalid); `drv` (1 when the asking client holds the lease); `seq` (last accepted). Each mode at extreme values gives ≤ 256 B, which `third_party/cjson` compiled into the test parses back.
- [ ] AC14 — **UI and telemetry.** The main screen gains one remote row, drawn with BALA-01's `sdk/ui` widgets in theme colours and redrawn only on change. It shows off / waiting for network / URL and token / driver connected. BALA-01 AC11's colour check passes over the new files. The intent map test covers the menu item. `/tmp/bala.txt` gains `remote off|wait|on|drive`, `rcmd <n>` (commands accepted) and `rrej <n>` (requests refused), keeping one fixed-width line. Its host test is updated.
- [ ] AC15 — **Board-script safety rule.** `test_bala_board_scripts.py` allows `bala --remote` and `bala --remote --port <n>`, and still refuses everything else. Recorded cases: allowed `run -b bala --remote --port 8080`; refused `bala --remote enable`, `bala --remote --enable`, `bala --motors`. The test also scans the `test_bala_remote` sources and the AC23 scripts for `enable` and fails on any hit.

### Test client
- [ ] AC16 — **`test_bala_remote`.** Usage: `test_bala_remote --host <ipv4> [--port <n>] --token <t> [--rate <hz>] [--seconds <s>] [--pattern status|drive|badtoken|second]`. The rate is 1..20, default 10. It uses `httpc`. It prints one final line: `ok=<n> err=<n> s200=<n> s403=<n> s409=<n> s429=<n> lat_ms p50=<n> p95=<n> max=<n>`. `drive` alternates speed ±0.3 and turn ±0.3 every second, sending at the rate. On normal end, SIGINT or stop, it sends one zero command. Manifest: `NET | FS_READ`, `requires: {net: true}`. It builds for m5stack-cardputer and lilygo-t-embed-cc1101. Its argument parser and statistics are pure and host-tested.

### RAM
- [ ] AC17 — **Ledger rows** (Q6). `boards/m5stack-core/ram_budget.yaml` `network` gains the remote's figures in NET-RAM-01's `{value, source, date, commit|basis}` form: `static_app`; `idle`; `one_client`; `driving`; `budget` (16384 B, the remote's peak increment over bala alone with the network up). Until AC20 they are `estimate` rows with the Context's basis. `netledger` validates the new section. `dbt ram-ledger table` prints it, and `project/net-ram-ledger.md` stays byte-identical to the generated table. `test_net_ram_ledger.py` (index) asserts `driving.value ≤ budget.value`.
- [ ] AC18 — **Build-checked scenario.**
  - `profiles/m5stack-core-default/profile.yaml` declares `network: {modes: [sta], sockets: 1, tcp_connections: 2, with: [bala]}` (Q6).
  - `dbt system size` gains a gating scenario `NET bala remote (sta)`. It charges the resident boot services without the launcher (ADR 031); `wifi_daemon` and bala, from their ELFs; the mode, the units, `in_flight`; the remote's `driving` figure. It checks the total against the `floor` rows.
  - A pytest builds a capacity file and fake app sizes in `tmp_path` and checks that the scenario appears; fails "cost unknown" without the remote's figures; fails when the total exceeds the floor; passes otherwise.
  - `python3 tools/dbt.py system size --profile m5stack-core-default` passes, or the Builder stops and reports (Q7). No acknowledgement entry is added for this scenario.
- [ ] AC19 — **Static cost recorded.** `static_app` is a `computed` row: bala's exec+data+bss from `dbt info` at the merge base and at the branch head, both commits named, and their difference. It is ≤ 8192 B. The page's flash cost is recorded separately (bytes in `sysbin`, blocks from `dbt system size`).

### Gates
- [ ] AC20 — **Measured figures** (orchestrator, M5Stack Core, during AC23). `free` (internal free, largest, low-water) and the netmem open-socket count are recorded at: P0 network up, launcher stopped, bala not running; P1 bala, remote off; P2 remote listening, no client; P3 one client, `--pattern status`, 60 s; P4 one client, `--pattern drive`, 60 s, motors disabled. P2-P4 minus P1 fill `idle`, `one_client`, `driving` as `measured` rows with the commit. P4's low-water drops by no more than 512 B between t = 20 s and t = 60 s. After `stop bala`, free is within 1 KiB of P0 and the open-socket count equals P0's.
- [ ] AC21 — **After committing:** `python3 tools/dbt.py test` passes; `make -C tests/host test` builds every new suite with `-Werror` (each listed before the `all:` rule); the ROADMAP LEG-17 suite count matches the Makefile; the CI pytest `FLOOR` is raised by the new count, with a comment; `python3 tools/dbt.py buildall` on m5stack-core passes with no new warning; `dbt system check` and `dbt system size` pass for `m5stack-core-default`; `git diff --name-only origin/main...HEAD -- kernel/ arch/ lib/ libdune/ platform/` lists only the AC5 files.
- [ ] AC22 — **Docs.** `docs/user/bala.md` "Drive from a phone or a PC" covers: put the phone on the robot's network, whichever it is; open the URL shown on the screen; what Stop, release and a lost link do (the robot stands still and keeps balancing); the motors are enabled on the robot only; the token changes at every start. `docs/dev/sdk/http-server.md` covers the shared wait, the drive-remote unit, the page and `httpc`. `docs/dev/posix-conformance.md` lists `getentropy`; `mkdocs.yml` is updated. ROADMAP (row, §6 rows for AC23-AC25) and CHANGELOG are updated. `test_wiki_is_product_docs.py` passes.

### Board, headless, motors never enabled (orchestrator)
- [ ] AC23 — **`tests/board/bala-remote-headless.yaml` (M5) and `tests/board/bala-remote-peer.yaml` (T-Embed, CardPuter).** The M5 script is one session, the robot on its base. Each script states the no-motor rule at its top. The transcripts go in ROADMAP §6.
  - R1: the T-Embed runs `run -b ap_smoke <ssid> --open`. On the M5: `run -b wifi_daemon`, `iw join --temp <ssid>`, `stop launcher`, `free` (P0).
  - R2: `run -b bala`. `/tmp/bala.txt` shows `remote off`. `free` (P1). `stop bala`.
  - R3: `run -b bala --remote`. stdout shows `bala: remote http://<addr>/?k=<token>`; `/tmp/bala.txt` shows `remote on`. `free` (P2). The orchestrator passes `<addr>` and `<token>` to the peer steps.
  - R4: the T-Embed runs `test_bala_remote … --pattern status --seconds 60`: `err=0`, `s200` ≥ 590, `p95` ≤ 100. `free` on the M5 (P3).
  - R5: the T-Embed runs `--pattern drive --seconds 60`: `err=0`, `p95` ≤ 100. On the M5, `/tmp/bala.txt` shows `remote drive`, `motors off`, `overruns 0`, `dt_max_us` ≤ 15000, `i2c_err 0`; `free` (P4).
  - R6: the client is killed mid-drive. Within 1.5 s the M5 telemetry leaves `drive`, and klog shows `bala: remote driver lost`.
  - R7: during a T-Embed drive, the CardPuter (station on the same open AP via `iw join --temp`) runs `--pattern second`: every command answers 409.
  - R8: `--pattern badtoken`: 403, then 429 after 5 tries. The right token is refused for 10 s, then accepted.
  - R9: during a drive, `stop bala`: klog shows `bala: remote off (stop)` and `bala: motors 0 (stop)`; the client reports connection errors, not hangs.
  - R10: R3-R9 run 3 times; the AC20 leak bounds hold after each.
  - R11: no klog alert and no task-watchdog reset.
  - The AP variant (Q8) runs only if `dbt system size` passes an `ap` declaration for the profile; otherwise the run records "AP + bala does not fit" with the figures.

### Board, owner session (one short scripted session, owner at the bench; may be pending at merge)
- [ ] AC24 — **One session with motors on, in this order.**
  - O1, wheels in the air: the phone opens the URL from the screen; the pad drives the wheels forward, back and turning; release stops them within 0.5 s; locking the phone or closing the tab stops them; "Enable motors" exists nowhere on the page.
  - O2, on the floor, balancing: drive 2 minutes; "Turn right 180°" from the page; Stop; turn off the phone's WiFi mid-drive: the robot stands still and keeps balancing.
  - O3: a PC browser drives while the phone holds no lease; the phone then gets "another client is driving".
  - O4: the page shows tilt, mode and battery, and the latency feels immediate (note p95 if the page displays it).
- [ ] AC25 — **LEG-37 boot check of the kernel change.** On the CardPuter, T-Embed, M5Stack Core and Guition: 3 cold boots each; `ps` shows the profile's resident services, and klog has no alert; on the M5, one `bala probe`.

## Out of scope
- Remote motor enable (Q3) and a remote motors-off (Q4). The motors are enabled and disabled on the robot only.
- TLS/HTTPS, WebSocket, SSE, mDNS names, QR codes, captive portals, cookies.
- Network management: bala never joins, hosts or configures a network. That is `wifi_daemon`/`iw`, `ap_smoke` today and NET-SVC-01's daemons later. No change to `ap_smoke`.
- Listen-interface exposure (`httpd_listen_on`, NET-SVC-01). The remote listens on all interfaces (Q15).
- Changes to BALA-01's control behaviour: controller, estimator, gains, trick profiles, arbitration rules and timeout.
- Apps other than bala, and boards other than the M5Stack Core for bala.
- Bspgen-generated files, `sdkconfig.defaults`, `dependencies.lock`.

## Risks
- **RAM fit, the main risk.** bala's 32 KiB pool, plus `wifi_daemon`, plus a station estimated at 45 KiB, may not fit beside each other on the M5 at all. The soft-AP on the M5 almost certainly does not. AC18 makes the shortfall a build failure, not a board surprise (Q7, Q8).
- **TIME_WAIT growth.** The server closes every connection first, so each 100 ms request may leave a TIME_WAIT control block. lwIP recycles them when its pool is full, but they are RAM while held. AC20's P4 stability bound catches growth.
- **Connection slots.** Browsers open speculative connections that hold one of the two slots until the 5 s request timeout; a `favicon.ico` request takes one too. The p95 bounds of AC23 and the owner's latency check in AC24 are where this shows.
- **Main-task stalls.** The server's response write can block the main task up to its timeout on a stalled client. The control thread is separate (AC9), so balance is unaffected; the UI may freeze. AC23 R5 checks `overruns 0`.
- **Plain HTTP on an open network.** Anyone on the network can read the token. Mitigations: per-start tokens, a single driver lease, a deadman that stands still, no remote enable. The docs advise a protected network.
- **ESP32 RNG quality.** The hardware RNG is a true random source only with RF on or with bootloader entropy. The remote runs with WiFi up, so it holds; it is documented in the HAL header.
- **ABI bump and LEG-37.** Every kernel links one more export, so AC25 runs on every bench board.
- **Arbitration with a person at the robot.** "Freshest live source wins" means a local press briefly overrides the phone, and the reverse (Q5).
- **Browser lifecycle events.** `pagehide`/`visibilitychange` behave differently on iOS Safari and Android Chrome. The server deadman is the guarantee; the page events are best effort (AC24 O1).
- **Port 80 in use.** Another server on port 80 on the same board gives `EADDRINUSE` (AC8). That is why AC23 puts `ap_smoke` on the peer, not on the M5.

## Open questions (defaults taken)
- Q1 — Entropy for the token: (a) a kernel `getentropy` export over a HAL seam, ABI bump; (b) a seed from IMU noise LSBs and `duneos_hal_monotonic_us` jitter, with no kernel change; (c) a fixed per-device secret (refused: it would sit in a file).
  Default: (a). It is the POSIX.1-2024 call, every later network feature (TLS, pairing, DHCP xids) needs it, and (b) is predictable to anyone who can see the robot.
- Q2 — The remote in-process in bala, or a separate `bala_remote` app talking to bala over `duneos_send`?
  Default: in-process. The remote only matters with WiFi up, which is exactly when RAM is tightest. A second app adds a task stack, a slot and a mailbox there, while the in-process static cost (~8 KiB) is irrelevant with WiFi down (~63 KB free).
- Q3 — Remote motor enable: (a) not offered; (b) the page may request it, which opens BALA-01's confirmation screen and needs VALIDATE on the M5 within 10 s.
  Default: (a). A person must press the robot's buttons in both cases, so (b) saves two presses and adds an attack surface and a code path.
- Q4 — A remote "motors off" (drops the robot)?
  Default: not offered. Cutting the motors while balancing is the abrupt stop the owner rules out; Stop = stand still. Runaway and fall already go to FAULT locally.
- Q5 — Arbitration between local and remote sources.
  Default: BALA-01's rule unchanged (freshest live source wins), so a person at the robot can always override for the 300 ms after a press.
- Q6 — Where the remote's figures and scenario are declared: (a) a new ledger section (e.g. `services.bala_remote`) plus a profile `network.with: [apps]` key that charges those apps in the launcher's place; (b) per-unit rows only, no app charge.
  Default: (a). Option (b) never charges bala, so the build could not check the real combination.
- Q7 — What if the AC18 scenario fails on the M5 with the measured or estimated figures?
  Default: the Builder first cuts the remote's own cost (page, buffers), then stops and reports the itemised shortfall to the orchestrator. No acknowledgement entry and no change to bala's `heap_size` without an owner decision.
- Q8 — AP on the M5 (robot hosts its own network).
  Default: the remote supports it unchanged (link-agnostic). It is board-run only if `dbt system size` passes with `modes: [ap]`; otherwise the result is recorded as not fitting.
- Q9 — Test-client HTTP: (a) `sdk/net/httpc.c` now, with NET-SVC-01 Scope 5's interface, which NET-SVC-01 then reuses; (b) raw sockets inside `test_bala_remote`.
  Default: (a). It is reusable, it avoids a second client later, and its pure part is host-tested.
- Q10 — Remote on by default?
  Default: off at every launch. It is on with `--remote`, `remote = 1` in `bala.conf`, or the menu item, so no listener exists unless asked for.
- Q11 — Default port.
  Default: 80, so the URL typed on a phone has no port; `remote_port` overrides.
- Q12 — Token strength and lockout.
  Default: 8 symbols from a 32-symbol alphabet (40 bits). 5 bad tokens within 10 s lock everything out for 10 s. A lockout is only a denial of driving, and the deadman makes it safe.
- Q13 — Where the token is shown.
  Default: on the screen and once on stdout (the serial console means physical access, and headless runs need it). Never in klog, `/tmp` or any file.
- Q14 — A generic page in the SDK or a bala page in the app?
  Default: generic, as an SDK asset file (`sdk/net/www/`) installed in flash, never compiled into an app (pad, Stop, an app-supplied action list from `/a`, generic status fields), per the owner rule that non-specific pieces go to the SDK.
- Q15 — Which interfaces the remote listens on.
  Default: all (`httpd_listen`). Per-interface exposure arrives with NET-SVC-01's `httpd_listen_on` as a `remote_listen` key, out of scope here.
- Q16 — Battery source.
  Default: the `battery_daemon` snapshot `/tmp/battery`, read as `ui_statusbar.c` reads it; `null` when absent.
- Q17 — Command rate and page timeout.
  Default: 10 Hz while a control is held, 250 ms abandon. Two lost requests fit inside the 300 ms arbitration timeout; status-only polling is 2 Hz.
- Q18 — Driver lease length.
  Default: 2000 ms without a command, so a takeover cannot happen while a driver is actively holding a control.
- Q19 — Ordering against NET-RAM-02.
  Default: the cycle starts once NET-RAM-02 has merged (orchestrator ordering), so AC18 uses measured M5 station figures and AC23 has `iw join --temp`. No script may fall back to a saved-network join.


**Amendment A (orchestrator, 2026-12-20).**
- **Built in parallel with NET-RAM-03 and LED-02.** Build on origin/main. The `bala_led_in_t.remote` hook goes in whichever of BALA-02 and LED-02 merges second, at its merge with main. Until then, keep the remote state in one small struct that a later merge can wire in one place.
- **Board runs.** AC23 and AC25 run after NET-RAM-03 merges, so they are not part of this cycle. The cycle ends at "verified".
- **No file reverts.** Never bring back an older version of a file with a git revert command (`checkout <rev> -- <path>`, `restore`): the harness ends the run on it. If a build rewrites `dependencies.lock`, leave it unstaged.
- **Roadmap location.** The pending board runs now live in `project/roadmap/board-runs-pending.md`, and the front page is `ROADMAP.md` (Now / Next / Waiting on the owner). Write rows there, never under a "§6".
- **Scratch worktrees** only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`.

**Amendment B (orchestrator, 2026-12-20, after verify round 1).**
- **Scope.** Added `kernel/duneos_kernel/src/entropy.c`, `tools/dbt/posix_profile.yaml` (so `getentropy` gets its row and `docs/dev/posix-conformance.md` is regenerated, AC5/AC22) and `project/port-inventory.md` (the `hal_random.c` row the inventory gate requires).
- **AC11(a) bounds.** The controller is out of scope, and the shipped controller's own local release (S5) of a comparable command already peaks near 9°. The deadman's property is that a silent remote stops the robot exactly as a released key does. S10 therefore asserts: the robot stays in RUN (no FALLEN or FAULT); peak |lean| ≤ S5's peak + 0.5°; at 3 s after the last post |speed| ≤ 12% of the commanded speed **and** ≤ S5's residual at the same instant + 0.01 m/s; the motors-enabled flag stays true throughout (this check is mandatory).
- **AC19 stays ≤ 8192 B.** It is a hard bound. Cut the remote's own resident cost (code, `.rodata`, per-connection state, buffers) to meet it. If after cutting it is still over, stop and report the itemised shortfall per Q7; never relax the bound, add an acknowledgement or change `heap_size`.

**Amendment C (orchestrator, 2026-12-21, after the 681 B shortfall: 8873 B measured against 8192 B).**
- Option 2 is chosen, because RAM is the owner's first priority. The fault recorder's ring (`bala_log`, about 6.4 KiB of `.bss`) moves out of `.bss` into one allocation from bala's own pool (`heap_size`), made once at start, before the control loop arms.
- If that allocation fails, bala does not arm. It shows and logs one clear refusal line naming the recorder and the size it asked for. It never runs without the recorder, and never retries the allocation in the loop.
- The recorder's behaviour is unchanged: same samples, same CSV dump, same ring length. Its host tests still pass unchanged, except where they construct the buffer.
- AC19 stays ≤ 8192 B, measured the same way. Record bala's `.bss` before and after in the AC19 row.
- `heap_size` is not raised. Record the pool's free space at start after the allocation as a probe line, so AC20's board run measures the headroom. If AC20 then shows the pool too tight, the orchestrator decides at that point.
- Also close the two small issues of the last report:
  - itemise the AC19 figure: exec, data and bss before and after;
  - add a host test for the address-reading code in `bala_remote_net.c`.
