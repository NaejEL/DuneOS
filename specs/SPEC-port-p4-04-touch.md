# SPEC — PORT-P4-04: GT911 touch input on the Guition JC4880P443C

Status: APPROVED (owner delegated defaults, 2026-12-18)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/input/**, kernel/duneos_kernel/include/duneos/input_ioctl.h, kernel/duneos_kernel/include/duneos/screen_idle.h, kernel/duneos_kernel/src/power/screen_idle.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, sdk/input/**, apps/system/bin/input/**, apps/system/bin/intents/**, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/input_map.py, tools/dbt/capability_map.py, boards/guition-jc4880p443c/board.yaml, profiles/guition-jc4880p443c-default/profile.yaml, tests/host/**, tools/dbt/tests/**, docs/adr/073-touch-input.md, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/019-linux-device-interface-semantics.md, docs/adr/068-launcher-core-and-fronts.md, docs/adr/README.md, docs/dev/**, docs/user/**, project/port-inventory.md, ROADMAP.md, CHANGELOG.md
Depends on: factory/port-p4-01 merged (board, riscv32 arch layer, `/dev/i2c-0` on the P4). It does not depend on the display slice or on INPUT-ISR-01.
Delivered when: the headless board run (AC17, H1 to H5) passes on the Guition and the Xtensa regression (AC17, H6) passes on the CardPuter and the T-Embed. The human launcher check (H7) is recorded as a pending row in ROADMAP §6 and runs in the display slice's board run.

## Context

Read on `factory/port-p4-01` @ 9321132f. rgkb index fresh.

**Board.** `boards/guition-jc4880p443c/board.yaml` declares I2C bus 0 (SDA 7, SCL 8, 100 kHz). The comment on that bus says the GT911 at 0x5D shares it with the ES8311 (0x18), the camera SCCB (0x36), CN3 and JP1. The "Left undeclared" block says `touch  GT911 on i2c 0; RST/INT disputed between sources (22/21 vs 3/none)`. The board has no display slice yet: no `display:` block, no `/dev/fb0`. The only button is BOOT on GPIO35, a strapping pin.

**What the sources say about RST and INT** (`/tmp/claude-1000/s/911370605756/scratchpad/guition/sources.md`, `dl/`):
- **RST 22 / INT 21.** [SBS] (`02_pinmap_and_connectors.md`, `09_board_constants.md`: "xiaozhi config, LCD&CSI schematic") and [TMS].
- **RST 3 / INT none.** [UMP] `board_p4_pins.h:47-51` ("verified on hardware"; its own comment says "community docs list GPIO21").
- **RST and INT not connected (`-1`/`NC`).** The Arduino basic and common BSP/LVGL examples.
- The LCD&CSI schematic sheet is not in the mirror. The vendor package [GDL] would settle the question but was not downloaded.
- Addresses: 0x5D, with 0x14 as the alternative.
- Coordinates: 480x800. The xiaozhi path uses `swap_xy 0, mirror_x 0, mirror_y 1`.

The coordinator said to adopt 22/21, cite the sources and keep both overridable. The design below also works with neither pin.

**Input stack today.**
- `kernel/duneos_kernel/src/drivers/input/drv_input.c` serves one merged node, `/dev/input/event0` (ADR 019 deviation E7).
  - Its ring holds 64 `input_event_t {time_ms, type, code, value}` events.
  - `drv_input_push_event()` is ISR-safe and stamps the time.
  - The ioctls are `INPUT_INJECT_EVENT` 0x01, `INPUT_GET_TOPOLOGY` 0x02 and `INPUT_GET/SET_SCREEN_OFF_S` 0x03/0x04.
  - The topology is a `static const` copied out whole: `*(input_topology_t *)arg = s_topology`.
- `input_ioctl.h` reserves `INPUT_EV_ABS 3`, `ABS_X 0`, `ABS_Y 1` and `ABS_PRESSURE 24` and says they are "reserved, not implemented".
  - It has no `EV_SYN` (deviation E3, deferred "later, with E1" in ADR 019's table).
  - It defines a single topology flag, `INPUT_TOPO_KEYBOARD`, and `INPUT_TOPOLOGY_VERSION 1`.
- `sdk/input/libinput.c` is the pure translation core (host-tested by `tests/host/test_input_intent.c` and `test_input_prefs.c`).
  - Its `default:` branch drops `INPUT_EV_ABS`.
  - `libinput_fd.c` turns a topology whose `version` differs from 1 into the empty map. Bumping the version would freeze every existing `.dap`, which is why ADR 042's amendments never bumped it.
  - The ALT double-click latch is armed only when `n_axes > 0`.
- `tools/dbt/input_map.py` `reachable_intents()` mirrors the topology on the Python side, and bspgen writes "Intents NOT reachable on this board" from it.
- `sdk/ui/ui_carousel.c:223-228` treats PREV/ALT_PREV and NEXT/ALT_NEXT the same way.
- ADR 042: apps dispatch on ten intents. Translation lives in the SDK and never in the kernel. A translator daemon was rejected because the single node has no fan-out.
- ADR 068 ("The two gaps…") leaves the touch path undecided. It names an `INPUT_EV_ABS` producer plus an SDK pointer read that a front hit-tests, and warns that translating a pointer into intents only would lose the position a grid needs.
- `docs/dev/writing-a-launcher-front.md:83` says the same.

**Screen idle.** `screen_idle.c` swallows the first event after the screen went off. For an `EV_KEY` press it also swallows that key's REPEAT and RELEASE. Any other event type passes after the first, apart from `EV_REL` during the wake grace. A touch contact is a stream of events, so today the rest of the contact that woke the screen would be delivered.

**I2C.** Kernel consumers share `i2c_bus.c` `i2c_transfer()`, which holds the bus mutex (the gpio expanders and fuel gauges already use it). Userspace reaches the same bus through `/dev/i2c-0` (`I2C_RDWR`, `DUNEOS_PERM_I2C`). `hal_gpio.h:27-48` offers `duneos_hal_gpio_set_intr()` with NEGEDGE.

**The userspace producer model** (`btn_gpio`, `kb_iomatrix`, `battery_daemon`) polls and injects. INPUT-ISR-01 (`specs/SPEC-input-isr-01.md` on `factory/input-isr-01`, approved, unmerged, ADR 069) moved buttons back into the kernel on interrupts. Its reasons: removing a polling task, and keeping the input lines usable as wake sources.

**`bin/input`** prints `EV_KEY` and `EV_REL` only, and stops on `KEY_ESC`, which a touch-only board cannot produce.

**Kernel driver or userspace daemon for the GT911: decided here as a kernel driver.** Figures come from the tree. The I2C cost is computed at 100 kHz.

| | Kernel driver on INT (chosen) | Userspace daemon (`/dev/i2c-0` + `INPUT_INJECT_EVENT`) |
| --- | --- | --- |
| RAM | one kernel task: stack 2560-3072 B like `screen_power.c:24-26`, plus TCB and about 100 B static, all internal | app slot 560 B + 4096 B default stack (`tools/dbt/cli.py:104`, `rambudget.py:138`) + TCB + manifest/image bookkeeping; code in PSRAM (P4 data pool) |
| Idle bus traffic | none: the controller raises INT only while touched | polls at 10-16 ms whether touched or not, i.e. 60-100 transactions/s on a bus shared with the audio codec |
| Latency, finger to event | INT edge + one read (2-byte register address + 1 + 8 bytes, about 1.2 ms) + push, about 2 ms | half to one poll period on average (5-16 ms) + the same read + an inject ioctl + a task switch |
| Wake source / sleep | the INT line can join ADR 069's sleep-ready state later | a polling task forbids light sleep (ADR 069 reasoning) |
| Without an INT pin | same task, polling at `poll_ms` | same as above |

The daemon's only advantage is "no kernel code". It loses on every figure, and the precedents point the same way: the encoder already lives in the kernel, and INPUT-ISR-01 moves the buttons there. The kernel emits raw evdev events only, never intents (ADR 042).

**How touch fits the intent model: decided here, recorded in a new ADR.**
1. **Events (kernel).**
   - `INPUT_EV_ABS` becomes real, with `ABS_X` and `ABS_Y`.
   - Contact is `INPUT_EV_KEY` `BTN_TOUCH` (0x14a, Linux's value; it collides with no DuneOS key code, all below 0x100).
   - A frame ends with a new `INPUT_EV_SYN` (0) / `SYN_REPORT` (0), emitted only by the touch producer. This lifts ADR 019's E3 for touch only.
   - Coordinates are in display pixel space, after a board-declared transform.
2. **Topology.**
   - A new flag bit `INPUT_TOPO_TOUCH` goes in the existing `flags` field.
   - The axis ranges come from a new appended ioctl `INPUT_GET_ABSINFO` (0x05).
   - `input_topology_t` keeps its layout, because the kernel copies the struct whole into the app's buffer and growing it would overflow every older `.dap`.
3. **SDK.**
   - The pure core turns touch frames into gesture intents, so every intent-only app works on a touch-only board.
   - It also exposes pointer samples (down/move/up/cancel with x, y), so a grid front can hit-test.
   - An app can turn off gesture intents, except edge-swipe BACK.
4. **Gestures.** A tap gives VALIDATE (the focused item, since an intent carries no position). A hold gives MENU. A vertical drag gives PREV/NEXT, a horizontal drag gives ALT_PREV/ALT_NEXT (the keyboard's Up/Down and Left/Right), and a swipe from the left edge gives BACK. The thresholds are in AC9.

## Scope

1. **ADR 073** "Touch input: absolute-pointer events, gesture intents and pointer samples" (next free number at merge; Q1) records decisions 1 to 4 above and the kernel-vs-daemon table. Amendments with one paragraph each:
   - ADR 042: touch is a topology the intents cover.
   - ADR 019: the E3 row is lifted for the touch producer, and the E9 row now covers implemented ABS.
   - ADR 068: the "Touch does not exist yet" gap is closed, pointing to ADR 073. The board name is corrected to JC4880P443C there (Q11).
2. **Board schema.** Add a `touch:` block to `board.yaml`, handled by bspgen and boardgen. Keys:
   - `type: gt911`, `i2c_id`, `addr`
   - optional `rst_pin` and `int_pin` (absent means not driven / polling)
   - optional `poll_ms`
   - `swap_xy`, `mirror_x`, `mirror_y`
   - optional `x_max` and `y_max` (absent means read from the controller)

   bspgen enables `CONFIG_DUNEOS_DRV_INPUT` and a new `CONFIG_DUNEOS_DRV_TOUCH_GT911`. It emits the pins and transform into the kernel's `board_config.h` and sets `INPUT_TOPO_TOUCH` in the generated topology. Touch counts as an input source in the `power.screen_off_s` check (`duneos-bspgen.py:389`). boardgen exposes a `touch` capability (ADR 068 names it for the grid front).
3. **Guition `board.yaml`.** Declare `touch:` with `rst_pin: 22`, `int_pin: 21`, `addr: 0x5D`, `mirror_y: true`. Each value has a `# source:` line citing [SBS]/[TMS], and the disagreeing [UMP] value is named in the comment. The "Left undeclared" line for touch goes. The bench result replaces or confirms the values after H3.
4. **Kernel GT911 driver** under `kernel/duneos_kernel/src/drivers/input/`, self-registered at priority 8 (bus consumer), on `i2c_transfer()`. Its parts:
   - reset and address select when `rst_pin` is declared, and probe at the declared address then the other one;
   - an INT-edge path (the ISR only signals; reads happen in task context), or polling when `int_pin` is absent;
   - a pure frame decoder and transform in its own translation unit, host-tested;
   - events pushed through `drv_input_push_event()`.

   It never writes the GT911 configuration area (0x8047-0x80FF). It writes only the buffer-status clear (0x814E) and the reset/INT pin levels.
5. **`input_ioctl.h`.** Append `INPUT_EV_SYN`, `SYN_REPORT`, `BTN_TOUCH`, `INPUT_TOPO_TOUCH`, `INPUT_GET_ABSINFO` and its POD struct. Remove the "reserved, not implemented" wording. Values are appended only.
6. **`screen_idle.c`.** A contact whose `BTN_TOUCH` press woke the screen is swallowed whole, up to and including its release frame.
7. **SDK `sdk/input/`.**
   - The pure core translates touch frames into gesture intents and pointer samples.
   - `duneos_input_open()` fetches the ABS ranges when `INPUT_TOPO_TOUCH` is set.
   - A read call returns both intents and pointer samples.
   - An app-set opt-out (`duneos_input_state_t`, like `alt_latch_off`) suppresses gesture intents except BACK.
   - `duneos_input_intent_label()` answers for a touch topology.
   - The header's portability notes name touch.
8. **Python mirror.** `input_map.py` `reachable_intents()` credits a touch topology, so the Guition's generated header lists no unreachable intent.
9. **Board-side tools.**
   - `bin/input` prints `ABS`, `SYN` and `BTN_TOUCH` lines.
   - A new `bin/intents` prints the intents and pointer samples libinput produces.
   - Both stop on a shell stop request (Ctrl-C, ADR 064).
   - Both go into `profiles/guition-jc4880p443c-default` `apps_flash`.
10. **Docs.** Touch sections in `docs/dev/` (adding a board: the `touch:` key; the SDK input page: pointer API and gestures; `writing-a-launcher-front.md` "Touch" paragraph), plus ROADMAP (Phase 28 next slices, §6 pending board runs), CHANGELOG and the port inventory if a new ESP-IDF touchpoint appears.

## Acceptance criteria

- [ ] AC1 — `docs/adr/073-touch-input.md` (or the next free number, Q1) exists with status Accepted or Proposed and records:
  - the event encoding (`EV_ABS` ABS_X/ABS_Y, `BTN_TOUCH` 0x14a, `EV_SYN`/`SYN_REPORT` 0/0);
  - the coordinate space;
  - `INPUT_TOPO_TOUCH` and `INPUT_GET_ABSINFO`;
  - the gesture table with the thresholds of AC9;
  - the pointer-sample API and the opt-out;
  - the kernel-vs-daemon table with the figures in Context.

  `docs/adr/README.md` lists it. ADR 042, ADR 019 (rows E3 and E9) and ADR 068 ("The two gaps") each carry an amendment pointing to it. Checked by reading the files. `test_wiki_is_product_docs.py` passes.
- [ ] AC2 — ABI is unchanged, and the check is mechanical:
  - `DUNEOS_ABI_VERSION` in `abi.h` is still 10;
  - `INPUT_TOPOLOGY_VERSION` is still 1;
  - `duneos_api_t` is unchanged;
  - a host test (in `tests/host/test_input_touch.c`) asserts with `_Static_assert` that `sizeof(input_topology_t)` and the offsets of `flags`, `keys` and `axes` equal their values before this change;
  - every constant from scope 5 is new: no existing `#define` value in `input_ioctl.h` changed (`git diff` shows additions plus the comment edits only).
- [ ] AC3 — `tests/host/test_gt911_frame.c` passes under `make -C tests/host test`. It drives the pure decoder with raw register bytes and checks:
  - (a) buffer-status bit 7 clear yields no event;
  - (b) 0 to 1 touch point yields `BTN_TOUCH` PRESS, `ABS_X`, `ABS_Y`, `SYN_REPORT`, in that order;
  - (c) the same point again yields nothing; a moved point yields only the changed axis or axes, then `SYN_REPORT`;
  - (d) 1 to 0 points yields `BTN_TOUCH` RELEASE then `SYN_REPORT`;
  - (e) a point count above 5 yields no event;
  - (f) with two or more points, only the track that started the contact is reported, and if it lifts the contact ends;
  - (g) `swap_xy`, `mirror_x` and `mirror_y` map the four corners (0,0), (x_max-1,0), (0,y_max-1) and (x_max-1,y_max-1) to the expected corners in all 8 combinations;
  - (h) every decoded read with bit 7 set is reported as needing the 0x814E clear.
- [ ] AC4 — A host test, or a pytest that scans the driver source, shows the driver issues no I2C write to an address in 0x8047-0x80FF. The only register it writes is 0x814E.
- [ ] AC5 — The driver probe follows this sequence, covered by a host test of the probe/reset sequence over a stub bus and GPIO (`tests/host/test_gt911_probe.c`):
  - with `rst_pin` declared, it drives the reset/INT address-select sequence for the declared address;
  - it reads product ID 0x8140;
  - an answer of `"911"` (or `"9110"`) at the declared address, or else at the other of 0x5D/0x14, gives one `klog_i` line naming the address, product ID, firmware version, X/Y range, mode (`int` or `poll`) and whether reset was driven;
  - no ACK at either address gives exactly one `klog_w`, leaves no task or ISR armed, and boot continues with `/dev/input/event0` still served.
- [ ] AC6 — `screen_idle` swallow rule. `tests/host/test_screen_idle.c` gains cases:
  - with the screen off, the contact `BTN_TOUCH` PRESS, N ABS+SYN frames, RELEASE, SYN delivers nothing;
  - the next contact is delivered whole;
  - every existing case still passes (key and `EV_REL` behaviour unchanged).
- [ ] AC7 — The pure core leaves existing apps unchanged:
  - `tests/host/test_input_intent.c` and `test_input_prefs.c` pass without edits to their existing assertions;
  - on a keyboard topology and on the T-Embed topology, feeding `EV_ABS`, `EV_SYN` and `BTN_TOUCH` events yields 0 intents;
  - on a touch topology the ALT latch never toggles (two taps 100 ms apart yield two VALIDATE).
- [ ] AC8 — `tests/host/test_input_touch.c` passes under `make -C tests/host test`. It feeds `input_event_t` frames to the pure core with a touch topology and ABS ranges 0..479 × 0..799, and checks the pointer samples:
  - one DOWN at the first frame of a contact, then MOVE on each changed frame, then one UP at release, each carrying x, y and time_ms;
  - a `BTN_TOUCH` PRESS arriving while a contact is open yields CANCEL for the open contact and no intent from it;
  - samples assemble at `SYN_REPORT`, never at a lone ABS event.
- [ ] AC9 — `test_input_touch.c` checks the gesture intents, with ranges 0..479 × 0..799 (slop 19 px, step 48 px on both axes (short side 480 / 10), edge band 29 px, edge travel 72 px):
  - **Tap.** Down then up within slop and under 600 ms yields exactly one VALIDATE, at release.
  - **Hold.** A contact within slop yields exactly one MENU, at the first frame with time ≥ down+600 ms, or at release if no frame arrives earlier. No VALIDATE follows it.
  - **Axis lock.** Once travel exceeds slop the axis locks to the dominant component for the rest of the contact. No tap or hold follows a locked contact.
  - **Vertical drag.** One intent per 48 px of travel (a tenth of the short side), emitted while dragging: finger moving up gives NEXT, down gives PREV.
  - **Horizontal drag.** One intent per 48 px: finger moving left gives ALT_NEXT, right gives ALT_PREV.
  - **Batch cap.** No event yields more than `batch_max` intents. A surplus is dropped, not carried over.
  - **Left-edge swipe.** A contact that starts at x < 29, locks horizontal and travels 72 px rightwards yields exactly one BACK and no ALT intent. Released earlier, it yields nothing, and a tap in the band is a VALIDATE.
  - **Opt-out.** With the opt-out set, tap, hold and drag yield no intent while pointer samples are unchanged. The edge swipe still yields BACK.
- [ ] AC10 — `duneos_input_intent_label()` on a touch-only topology returns "Tap" (VALIDATE), "Hold" (MENU), "Edge" (BACK) and "Swipe" (PREV, NEXT, ALT_PREV, ALT_NEXT), and NULL for TEXT and ERASE. Asserted in `test_input_touch.c`. Keyboard and T-Embed labels are unchanged (existing tests).
- [ ] AC11 — A pytest (`tools/dbt/tests/test_touch_topology.py`) regenerates into `tmp_path` per LEG-38 and reads no gitignored file. It checks that:
  - bspgen on the Guition `board.yaml` writes `CONFIG_DUNEOS_DRV_INPUT=y` and `CONFIG_DUNEOS_DRV_TOUCH_GT911=y` into `sdkconfig.board`;
  - bspgen writes the touch address, the RST/INT pins (or their absence), the transform flags and the `INPUT_TOPO_TOUCH` bit into `board_config.h`;
  - the "Intents NOT reachable" line names none;
  - a copy of the board with `rst_pin` and `int_pin` removed still generates, in poll mode;
  - `reachable_intents()` of a touch topology is all nine non-NONE intents;
  - bspgen rejects a `touch:` with an unknown `type` or `i2c_id`, naming the key;
  - no other board's generated output changes (byte comparison of the CardPuter and T-Embed `board_config.h`/`sdkconfig.board` before and after).

  `test_board_facts_cited.py` passes with the new pins.
- [ ] AC12 — `grep -rn "esp_\|gpio_num_t\|i2c_master" kernel/duneos_kernel/src/drivers/input/` reports no new hit. `test_ram02_static_ram.py` passes (the INT ISR allocates nothing). `dbt port-inventory --check` passes.
- [ ] AC13 — Builds:
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `guition-jc4880p443c`, `m5stack-cardputer` and `lilygo-t-embed-cc1101`;
  - `python3 tools/dbt.py buildall` passes;
  - `python3 tools/dbt.py test` passes.
- [ ] AC14 — The PR states the size growth of `libinput` per linking app, measured with `dbt info` on `launcher`. `dbt system size` passes for `cardputer-release`, `t-embed-release` and `guition-jc4880p443c-default`.
- [ ] AC15 — `bin/input` on an event stream prints one line per `EV_ABS` (axis name and value), `EV_SYN` and `BTN_TOUCH` (press/release), keeping its existing `KEY`/`REL` lines. `bin/intents` prints each intent name and each pointer sample (phase, x, y). The line formats are documented in their source. Both manifests pass `test_input_pref_readers_need_fs_read.py` and `symcheck` (no unexported import).
- [ ] AC16 — Docs. The SDK input page and `docs/dev/adding-a-board.md` describe `touch:`, the pointer API and the gesture table. `writing-a-launcher-front.md` no longer says "There is no pointer input yet". The header comment of `sdk/input/include/duneos/input.h` names touch. ROADMAP's next-slices line for GT911 points to this spec, and §6 has the board-run table of AC17. CHANGELOG has an entry.
- [ ] AC17 — Board run (LEG-37), one table in ROADMAP §6.

  On the Guition (USB 3-1, `jtag_shell`, headless reading; the owner performs the touches one instruction at a time):
  - **H1.** The boot `klog` carries the AC5 probe line with address 0x5D, product 911, X/Y range and mode, and no `touch`/`i2c` warning. Three cold boots give the same result.
  - **H2.** `input` while the owner touches the four corners and the centre: each touch prints `BTN_TOUCH` press, ABS_X/ABS_Y, SYN and release. The corner values are within 5 % of the range of the corner the owner touched. If not, the transform flags are corrected in `board.yaml` and H2 is rerun.
  - **H3.** The INT/RST verdict, recorded in `board.yaml` as `# source: bench <date>`:
    - with `int_pin: 21` declared, the mode is `int` and H2 produced events (INT is wired to 21);
    - with `rst_pin: 22` declared, the probe answered at the declared address;
    - if either fails, the pin is removed, H1 and H2 pass in the degraded mode, and the result is recorded.
  - **H4.** `intents`:
    - 10 taps print exactly 10 VALIDATE;
    - a 1 s hold prints one MENU;
    - an upward vertical swipe over half the screen prints NEXT four to five times;
    - a leftward swipe prints ALT_NEXT;
    - a swipe from the left edge prints one BACK.
  - **H5.** Two minutes of continuous dragging: no `klog` I2C or touch error, no watchdog or end-of-stack watchpoint report, and the touch task's stack high-water mark is recorded. `free` INTERNAL reads the same before and after.

  On the CardPuter and the T-Embed:
  - **H6.** Launcher, waves, files and the vkbd behave as before (the INPUT-03 checklist subset), because every libinput app's link set changed.

  Deferred to the display slice:
  - **H7 (human).** The shipped launcher is navigated by touch alone: swipe moves, tap launches, edge swipe returns.

## Out of scope

- The touch grid launcher front (`launcher_<style>`), pointer-driven on-screen keyboard and per-front icon sizes (ADR 068's second gap). Those are their own specs.
- The display (ST7701S DSI), its rotation, and any display-orientation logic beyond the board transform of scope 2.
- Multi-touch: Linux `ABS_MT_*`, two-finger gestures, pinch. `ABS_PRESSURE` and point size are not emitted.
- GT911 gesture-wake, controller config or firmware writes, and calibration UI.
- Sleep-ready and wake-source integration of the INT line (ADR 069 / INPUT-ISR-01, PWR-02). This is a follow-up row once INPUT-ISR-01 is on main.
- Fixing ADR 019 E1/E2 (event struct, Linux key values) or making E3 general (adding `SYN_REPORT` to keys, buttons or the encoder).
- A second `/dev/input/eventN` node (E7 stays). "event*" in the need is served by event0.
- `DUNEOS_ABI_VERSION`, `INPUT_TOPOLOGY_VERSION`, and the layout of `input_topology_t` and `input_event_t`.
- bspgen-generated files edited by hand. Other boards' `board.yaml`. The Xtensa HAL.
- Migrating raw `KEY_*` readers (g_shell keeps `requires: {keyboard: true}`). The BOOT button as an input (Q9).

## Risks

- **Pins and the source disagreement.** If 22/21 are wrong, the board degrades to probe-only: driving a pin that is not the reset is harmless if it is unrouted, and the INT edge simply never arrives. The fallback order covers it: no INT edge within a frame period of the probe, then H3 removes the pin, then poll mode. Pin 22 must not collide with another declared function. Nothing on the board uses 21/22 according to `drivers-gap.md`.
- **Address-select race.** Driving INT during reset picks 0x5D or 0x14. With RST undriven, the address depends on the power-up state, hence the dual-address probe.
- **Shared I2C bus.** The ES8311 and camera sit on the same mutex. A hung transaction blocks the touch task, and a stuck SDA wedges both. HAL transfers must carry a finite timeout, and consecutive errors back off with one `klog_w` and never spin (BRICK-01: the board's only recovery is the USB-Serial/JTAG). i2cscope's sniffer repurposes SCL/SDA (`i2c_bus_reinit`) and silences touch while it runs.
- **Ring overflow during a drag.** At 100 frames/s × 3-4 events, the 64-entry ring holds about 160 ms. A slow reader loses frames, and possibly the release. AC8's CANCEL on a new PRESS bounds the damage to one lost gesture. Deduplicating unchanged frames (AC3c) keeps the rate down.
- **Size on Xtensa.** Every GUI app links `libinput.c`. Gesture code grows each one on `cardputer-release`, whose sysbin block margin is tight (CLAUDE.md POSIX-02). AC14 measures it, and Q8 holds the fallback.
- **LEG-37.** Kernel link set on the P4 and app link sets on all boards change, so H1 to H6 are mandatory before merge. The new kernel task's stack is sized and measured with the end-of-stack watchpoint armed.
- **Merge conflicts with INPUT-ISR-01**, which also edits `drivers/input/**`, `screen_power`/`screen_idle` and bspgen input emission. Whichever lands second rebases. Neither changes the other's event codes.
- **Naming.** `usb_touch.h` (the 1200-baud "touch", RESET-01) already exists. New files and symbols say `gt911`/`touchscreen`, never bare `touch`.
- **The 600 ms hold** shares the T-Embed knob threshold, but `input.long_ms` (SETTINGS-07) does not apply to it (Q6). A user who tuned the knob sees a different touch threshold.

## Open questions

- Q1 — ADR number: (a) 073; (b) 070, the gap below 071; (c) whatever is next free at merge.
  Default: (c), written as 073 in this spec. 069 belongs to INPUT-ISR-01 and PWR-02 extends it, and 070 has no known owner, but a number reserved elsewhere is cheaper to dodge than to renumber.
- Q2 — Producer: (a) kernel driver on INT, polling fallback; (b) userspace daemon over `/dev/i2c-0`.
  Default: (a), per the table in Context. No idle bus traffic, about 2 ms instead of 5-16 ms, about 3 KB instead of about 5 KB internal, and a future wake source. It follows the encoder and INPUT-ISR-01 precedent.
- Q3 — Frame delimiter: (a) `EV_SYN`/`SYN_REPORT` as in Linux; (b) a fixed order with ABS_Y last.
  Default: (a). A move along one axis sends only that axis, so (b) cannot express it without resending both. It is Linux-faithful and lifts E3 only where it is needed.
- Q4 — Coordinate space: (a) display pixels after the board transform, range from `INPUT_GET_ABSINFO`; (b) raw controller coordinates, apps transform.
  Default: (a). Apps hit-test against `FB_GET_INFO` geometry with no board knowledge, matching the board independence of ADR 042. If the display slice later rotates the framebuffer, the transform flags move with it in `board.yaml`.
- Q5 — Gesture mapping: (a) as AC9 (tap VALIDATE, hold MENU, vertical PREV/NEXT, horizontal ALT_*, left-edge BACK); (b) swipes on release only, one intent per swipe; (c) BACK by a two-finger tap.
  Default: (a). It mirrors the keyboard's Up/Down vs Left/Right, which the carousel and one-axis widgets already accept as both pairs. Live stepping gives feedback during a drag. Left-edge BACK is the phone convention and needs one finger.
- Q6 — Does `input.long_ms` apply to the touch hold? (a) no, a fixed 600 ms in v1; (b) yes.
  Default: (a). `duneos_input_apply_prefs()` only rewrites keys that declare `intent_long`, and extending it touches the SETTINGS-07 contract. It is a follow-up if asked.
- Q7 — Pointer apps and gestures: (a) gesture intents on by default, an app opt-out that keeps edge BACK; (b) pointer mode off by default and an opt-in; (c) gestures always on.
  Default: (a). Intent-only apps get touch with zero source change, and a grid front opts out of tap/drag intents but keeps the system-wide way back.
- Q8 — If AC14 shows `cardputer-release` losing its block margin: (a) put the gesture code in its own TU (`libinput_touch.c`) linked only by apps that list it; (b) accept the growth.
  Default: (a), only if the margin check fails, otherwise one TU. It follows ADR 042's "each app lists what it links" rule.
- Q9 — BOOT (GPIO35) as a BACK button after boot: (a) not in this slice; (b) declare it.
  Default: (a). It is a strapping pin, edge-swipe BACK already covers BACK, and a held BOOT at reset enters download mode. Leave it to a later decision with INPUT-ISR-01's button path.
- Q10 — Default `poll_ms` without INT: (a) 10 ms; (b) 16 ms.
  Default: (a). It matches the GT911's report rate of about 100 Hz and the 10 ms of `btn_gpio`/`kb_iomatrix`.
- Q11 — ADR 068 spells the board "JC4880P433C". Fix it in the same change? (a) yes, in the amendment edit; (b) leave it.
  Default: (a). The CLAUDE.md rule is to correct a wrong claim everywhere in the same edit, and this spec already amends that ADR section.
- Q12 — The human launcher check (H7) without a display: (a) deferred to the display slice's board run as a pending ROADMAP §6 row; (b) block delivery on it.
  Default: (a). Gestures are proven headless by `intents` (H4). The launcher on a 480x800 panel is the display slice's acceptance.
