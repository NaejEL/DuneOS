Status: DELIVERED
Blocking questions: none
Files scope: arch/xtensa_esp32s3/hal/hal_encoder.c, kernel/duneos_kernel/src/drivers/input/enc_decode*, kernel/duneos_kernel/src/drivers/input/enc_quadrature.c, kernel/duneos_kernel/src/drivers/input/hal_encoder_fallback.c, kernel/duneos_kernel/src/drivers/input/drv_input.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, tests/host/Makefile, tests/host/.gitignore, tests/host/test_enc_*.c, ROADMAP.md, specs/SPEC-enc-02-encoder-ccw-loss-and-stray-reversals.md, .github/workflows/ci.yml
Depends on: SPEC-enc-01-encoder-fast-rotation
Priority: 2

# SPEC — ENC-02: the T-Embed encoder still drops detents and emits stray reversed steps after ENC-01
## Context

PO hardware session, 2026-12-11. Board `lilygo-t-embed-cc1101`, main 778ad41 (ENC-01 merged), image `hw-te-default`. The `input` command (`apps/system/bin/input/input.c:62-63`, one `REL wheel ±1` line per event) ran over jtag_shell. The PO felt R = 24 clicks per turn. Raw windows are in the session's `A-ENC-*.txt`. The verdicts are in `results.md` §ENC-01. Here are the windows in compact form:

| Run | Observed | Expected |
| --- | --- | --- |
| H5 slow, 10 detents each way | `++++++++++----------` | same — PASS |
| H1 slow CW, one turn | `++-+` then 21 `+` (23 +, 1 −) | 24 + |
| H1 slow CCW, one turn | 22 − | 24 − |
| H2 fast CW ×5, one flick each | 24, 24, 24, 24, 25 lines, all + | 24 + |
| H3 fast CCW ×5 | 18, 20, 20 (`-+-+` then 16 −), 19, 18 | 24 − |
| H4 2 fast CW + 2 fast CCW ×3, "end on the mark" | `--`+41`+`+19`-`+`+`+17`-`; 17`+`+`-`+23`+`+3`-`+`+`+35`-`; 43`+`+19`-`+`+`+17`-` → net +4, +2, +8 | 48 +, 48 −, net 0 |

Two facts in the data have not been noted yet:

- **Every H4 window holds exactly 80 lines.** The capture harness (`rel_window`, session script) has no line cap. Two CW legs give 41-43 `+`, while H2 gives 24 per flick (48 expected). The CCW legs are short at the tail. `drv_input_push_event` (`kernel/duneos_kernel/src/drivers/input/drv_input.c:54-60`) silently drops the **newest** event when its 64-slot ring is full (`:30`). If the `input` reader falls behind over jtag_shell during a ~96-event burst, the ring overflows and the end of the window is lost. That loss is the CCW leg, so the net is positive. H4's net is therefore not evidence of a CCW loss in the decode path. Three identical totals are not proof of a cap either, so this needs a measurement.
- **The stray steps sit mostly at gesture boundaries.** H4 runs 1 and 3 have their isolated `+` after 19 `−`. That is where one CCW flick ends (H3: 18-20 per flick), so it falls on the regrip between the two CCW flicks. The H1 and H3 reversals come at motion start. The only stray step in the middle of a sustained fast leg that a gesture boundary does not explain is H4 run 2: a `−` after 17 `+`, while a CW flick gives 24.

### What a human gesture can explain and what it cannot (PO input)

| Symptom | Gesture can explain? | Why |
| --- | --- | --- |
| Fast CCW 18-20 vs 24 (H3) | **Yes** | A CCW flick can cover less than a full turn. Without a mark-to-mark or raw-count reference, a short flick cannot be told from a lost detent. CW flicks hitting 24 under the same protocol suggest a firmware loss but do not prove one (CW and CCW are different wrist motions). |
| Slow CCW 22 vs 24, slow CW 23 net 22 (H1) | **Yes** | Clicks were counted by feel. |
| Reversed step at motion start or at a direction change (H1 `++-+`, H4 `--+…`, `…+---+…`) | **Yes** | A finger backing off or regripping produces a genuine reverse detent. |
| `-+-+` at the start of a fast CCW flick (H3 run 3) | **Weakly** | Two back-and-forth detents in under one flick start is unusual but possible. |
| Single opposite step in the middle of a sustained fast leg (H4 run 2, `−` after 17 `+`) | **No** | A human does not reverse exactly one detent mid-flick and carry on. This is the only firmware-only datum. |
| H4 net ≠ 0 despite "end on the mark" | **No, but not decode either** | Ending on the mark makes the physical net zero. This leaves firmware **or** measurement: see the 80-line ceiling above. |
| H2 run 5, 25 lines | **Yes** | Overshooting the mark by one click. |

### Candidate firmware causes, ranked (checked against the code, not assumed)

1. **Input ring overflow drops the newest events: explains H4 net and ceiling, not H3.** `drv_input.c:56-60` drops on full with no counter and no log. The reader is a shell app printing one line per event to the USB-Serial-JTAG console. This cause is in the firmware but downstream of decoding. It is reproducible on the host only as a model of the ring policy, and `drv_input.c` is not pure: it uses FreeRTOS and portMUX. It cannot explain an 18-event H3 window (18 < 64).
2. **The PCNT backend leaves the encoder pins without pull-ups: plausible, not confirmable from the repo.** `hal_encoder.c` never configures pulls. IDF's `pcnt_new_channel` only does `gpio_func_sel` + `gpio_input_enable` (`esp_driver_pcnt/src/pulse_cnt.c:808-826`). The fallback backend does set `DUNEOS_GPIO_PULL_UP` on both pins (`hal_encoder_fallback.c`, `duneos_hal_encoder_open`). `board.yaml:213-216` declares no pull for the encoder, unlike the buttons (`:202`, `:210`). Suppose GPIO4/5 have no external pull-up on the T-Embed. Then an open contact floats, edges get slow or noisy, and PCNT samples the level pin wrongly. The decisive point for this board: at `counts_per_detent: 2`, **one edge counted with the wrong sign is a 2-count error, i.e. exactly one detent lost or reversed**. That matches both symptoms. The direction asymmetry would come from which contact is opening while the other one's edge is sampled. The schematic or an idle-level read on hardware settles it. A host test cannot reproduce it electrically.
3. **Wrong-sign counts from level sampling during contact bounce.** PCNT counts each edge with the *instantaneous* level of the other pin (`hal_encoder.c:115-134`). It does no transition validation. Suppose the level pin is still bouncing when the other pin's edge arrives, which happens in fast rotation when the two contacts change close together. The edge is then counted with the wrong sign, which again costs one whole detent at D = 2. A host replay of an A/B sequence through a model of the configured channel actions can reproduce this.
4. **IDF accumulation races: symmetric, so not a cause of the asymmetry on its own.** A limit event arriving between `pcnt_ll_get_event_status` and `pcnt_ll_clear_intr_status` (`pulse_cnt.c:1029-1036`) is cleared without being added to `accum_value`, losing 4 counts (2 detents). The half-limit compensation in `pcnt_unit_get_count` (`:486-520`, "DIG-683") at limits ±4 has a margin of 2 counts. Both are direction-symmetric in code and need µs-scale coincidences. They rank low unless the raw count shows multiples of 4 lost.
5. **`enc_decode`: ruled out by reasoning.** `enc_decode.c` uses truncating division and moves the reference by whole multiples of D. It has no direction-dependent branch, so the output for a mirrored count sequence is the exact negation. A reverse step requires the count to reach ref ∓ D. The decode cannot create an asymmetry. It can only pass on a count error.
6. **Edge/level action table: ruled out.** Re-derived for both channels against the Gray sequence 00→10→11→01, and `hal_encoder.c:26-32` matches the configuration at `:115-134`.
7. **5000 ns glitch filter: ruled out for edge loss** (ENC-01 arithmetic: edges about 2 ms apart in a fast flick). A filter consistently applied to both the edge and level paths of the same GPIO cannot create a wrong-sign count. It stays a candidate only if the S3 filters the level path differently, which the repo cannot settle.

**Consequence.** Nothing in the repository proves a firmware cause of the H3 deficit. Candidates 2 and 3 are the only mechanisms that fit "lost detents + isolated reversal, asymmetric". Only candidate 3 is host-reproducible. Candidate 1 is real code behaviour and probably explains H4. The spec is therefore conditional, as the PO asked.

## Scope

Two parts, the second conditional.

**Part A (always delivered): host replay and measurement method.**
- A host suite replays A/B quadrature *level sequences*. It runs them through a pure model of the PCNT channel actions as configured in `hal_encoder.c`, then through `enc_decode`, and covers bounce at motion start, fast CCW, genuine reversals and mirror symmetry.
- A gesture-free hardware measurement, available on the merged tree without editing sources, reports for each observation window:
  - the raw accumulated PCNT count delta,
  - the detents emitted by the decode,
  - the events dropped by the input ring.
- The procedure counts against a physical mark over whole turns. A correct path gives `raw delta = ±turns·R·D`, `emitted = raw delta / D`, `dropped = 0` and `lines read = emitted`. Each equality isolates one layer: hardware counting, decode, and delivery. No gesture can change the raw delta between two mark alignments.
- ROADMAP.md gets an ENC-02 entry containing the gesture table, the ranked candidates with a verdict each, and the branch taken.

**Part B (only if a host replay reproduces a firmware cause): the fix.**
- The fix ships with the reproducing replay cases. The test bites: the case fails against a reference model of the ENC-01 path and passes against the fixed path, and both are asserted. This is the same pattern as ENC-01 AC3.
- If no firmware cause is reproduced on the host, Part B is empty. The decode and PCNT behaviour stay as they are, apart from the diagnostic hook, and ROADMAP says so explicitly.

## Acceptance criteria

Host and build:

- [ ] AC1 — A host test target replays A/B level sequences. It is either new, named `test_enc_*`, or an extension of `test_enc_decode`, and it is listed in `TESTS` (`tests/host/Makefile:9-13`) and `tests/host/.gitignore`. It compiles `kernel/duneos_kernel/src/drivers/input/enc_decode.c` from the shipped tree under `-Wall -Wextra -Werror`. `make -C tests/host test` passes, and CI runs it through `.github/workflows/ci.yml:23`.
- [ ] AC2 — The replay asserts at least the following, each for D = 2 and D = 4:
  - (a) a clean slow turn of 24 detents CW emits exactly 24 `+1`, and CCW exactly 24 `−1`;
  - (b) **bounce at motion start**: the first contact toggles 1, 2 and 3 extra times before the second contact moves, in both directions, and the output is exactly the true detents with no opposite-sign event;
  - (c) **fast CCW**: 24 detents with minimal edge spacing emit exactly 24 `−1`, and the same sequence mirrored emits exactly 24 `+1`;
  - (d) **mirror property**: for 1000 random sequences, the mirrored sequence emits the exact negation;
  - (e) **genuine reversal preserved**: a sequence holding one real back detent (finger back-off) emits exactly that one opposite event. A fix may not suppress real reversals.
- [ ] AC3 — The replay includes at least one case modelling candidate 3: the level pin bounces across the other pin's edge. The test states whether the ENC-01 path (PCNT model + `enc_decode`) produces a lost or reversed detent on it.
- [ ] AC4 — Branch decision, verifiable by inspection of the diff plus `ROADMAP.md`. Exactly one of these holds:
  - **Fix**: some AC2/AC3 case fails against an in-test reference model of the ENC-01 path and passes against the shipped code, and the test asserts both outcomes.
  - **Method only**: `git diff <merge-base> -- kernel/duneos_kernel/src/drivers/input/enc_decode.c` is empty, and the diff of `arch/xtensa_esp32s3/hal/hal_encoder.c` only adds the diagnostic of AC5. The ROADMAP ENC-02 entry says "no firmware cause reproduced on host".
- [ ] AC5 — Diagnostic. A build-time switch, off by default, makes the three numbers of Part A (raw count delta, detents emitted, ring drops) observable on the T-Embed over jtag_shell for each observation window, without editing sources. Nothing in it calls a task-context API from the PCNT ISR. With the switch off, the T-Embed default build has no trace output.
- [ ] AC6 — ROADMAP.md has an ENC-02 entry containing the gesture table, candidates 1-7 each marked *reproduced on host* / *ruled out (file:line)* / *needs hardware*, the branch taken (AC4), and the hardware procedure of P1-P4 below. The ENC-01 entry keeps its own history: its folded-in "ENC-02" (ISR-safe push) is not rewritten (see Q1).
- [ ] AC7 — `counts_per_step` semantics and the ABI are unchanged. `git diff <merge-base> -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/include/duneos/input_ioctl.h kernel/duneos_kernel/include/duneos/hal_encoder.h sdk/ libdune/ tools/duneos-bspgen.py tools/dbt/boardgen.py boards/` is empty, and `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC8 — `python3 -m pytest tools/dbt/tests -q` is green, including `test_magic_literals.py`: both HAL files and `enc_decode*` give zero findings, and no waiver is added.
- [ ] AC9 — With `.duneos_board` = `lilygo-t-embed-cc1101`, `python3 tools/dbt.py flash kernel --build-only` passes with no new warning, both with the diagnostic switch off and on. `python3 tools/dbt.py buildall` passes.
- [ ] AC10 — CardPuter (no encoder), with `.duneos_board` = `m5stack-cardputer` after a fullclean:
  - `xtensa-esp32s3-elf-nm build/duneos.elf | grep -Ec 'hal_encoder|enc_decode|enc_quadrature'` returns 0.
  - If `drv_input.c` is untouched, `idf.py size` totals are identical to the merge-base and no CardPuter run is owed.
  - If `drv_input.c` changed (for example a drop counter), a CardPuter boot with keyboard navigation and g_shell typing is owed as a post-merge LEG-37 check and is recorded in ROADMAP.

Post-merge hardware (LEG-37; the need puts the T-Embed re-run after merge). The tester reports results in ROADMAP ENC-02. Diagnostic switch on. "Mark" = a physical mark on the knob aligned to a reference on the case.

- [ ] P1 — Five fast CW flicks, then five fast CCW, each **mark to mark**, one window per flick. For each window, record the raw delta, emitted detents, ring drops and `input` lines. Pass: raw delta = ±R·D, emitted = raw/D, drops = 0, lines = emitted.
- [ ] P2 — The ten slow detents each way of H5 and one slow turn mark to mark each way, with the same four numbers. Pass: as P1.
- [ ] P3 — The H4 protocol (2 fast CW + 2 fast CCW ending on the mark, ×3). Pass: raw net 0. Record emitted, drops and lines to settle whether the 80-line ceiling was ring overflow.
- [ ] P4 — Interpretation is recorded per window. If the raw delta is off, the cause is hardware counting (candidates 2/3/4/7). If raw is right but emitted is off, it is the decode. If emitted is right but lines are fewer, it is delivery (candidate 1). If all match, the original symptom was the gesture.

## Out of scope

- bspgen, boardgen and every generated file.
- `board.yaml` values (`counts_per_detent`, `glitch_filter_ns`, `counts_per_step`, any new pull key) and `counts_per_step` semantics.
- `libinput.c`, `ui_carousel.c`, launcher, waves.
- `abi.h`, `input_ioctl.h`, the `hal_encoder.h` callback contract.
- The ring size or drop policy of `drv_input.c`, beyond making drops observable (see Q3).
- Enabling pull-ups on the encoder pins without a host reproduction or a cited schematic (see Q2).
- The fallback's sampling rate.
- `arch/xtensa_esp32` beyond what AC9 builds imply.
- Rewriting ENC-01's ROADMAP history.

## Risks

- **LEG-37.** The T-Embed run is post-merge by the need's decision, so a regression in a Part B fix reaches main before any board sees it. Only host replay guards the decode. The PCNT model in the test can diverge from the silicon, and a host-green fix of candidate 3 may change nothing on hardware. P1-P4 are the only proof.
- **Diagnostic from ISR context.** The PCNT callback runs in a non-IRAM-safe ISR. A trace that formats or logs there breaks the ISR-safety ENC-01 AC10 just established. The switch must be off by default, and when off it must compile to nothing.
- **Drops counted inside `drv_input.c`.** This touches a file linked on the CardPuter. Kept under the switch, which depends on the encoder driver the CardPuter lacks, its object code there is unchanged; AC10 still owes a CardPuter boot because the file changed.
- **Debouncing as a fix.** Any validation that swallows short opposite motions will also eat genuine one-detent reversals. AC2(e) guards this.
- **No margin at D = 2.** Any single wrong-sign edge is a whole detent. A fix that merely shifts the error rate will look like an improvement on a gesture-noisy protocol, which is why P1 uses raw counts, not felt clicks.
- **Kernel heap.** The CardPuter has ~50-80 KiB free. The diagnostic adds nothing there when the switch is off.

## Open questions

- Q1 — The name "ENC-02" was already used in ENC-01 for the ISR-safe `drv_input_push_event` fold-in (`specs/SPEC-enc-01-encoder-fast-rotation.md` AC10, ROADMAP ENC-01 entry "ENC-02 folded in"). Options: (a) keep ENC-02 for this item and add a one-line disambiguation in the new entry; (b) call this item ENC-03.
  Default: (a). The PO named it ENC-02. The new entry states that the folded-in sub-item of ENC-01 is unrelated, and ENC-01's text is left untouched.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Pull-ups on GPIO4/5 (candidate 2). Options: (a) enable the internal pull-ups in the PCNT backend as part of ENC-02, mirroring the fallback; (b) only report the idle pin levels and pull state in the diagnostic, and decide after P1; (c) decide from the T-Embed schematic now.
  Default: (b). The PO made code changes conditional on a host-reproduced cause, and an electrical cause cannot be reproduced on the host. If the Builder can cite the schematic showing no external pull-ups, the ROADMAP entry records it as the leading P1 hypothesis.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Ring overflow (candidate 1). Options: (a) make drops observable only, via the diagnostic; (b) also change the policy, for example a larger ring or drop-oldest.
  Default: (a). The policy is shared with `btn_gpio`/`kb_iomatrix`, which are linked on the CardPuter, and nothing yet proves the overflow happened.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Form of the diagnostic switch. Options: (a) a Kconfig option, default n; (b) a compile-time define in the HAL; (c) a permanently compiled counter read through a new ioctl.
  Default: (a). It is off by default, adds zero code when off, and can be enabled per build without editing sources. (c) would touch `input_ioctl.h`, which is out of scope.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Where the measurement procedure lives. Options: (a) the ROADMAP ENC-02 entry only; (b) also `docs/testing.md`.
  Default: (a). It keeps the prose small (PO preference), and the procedure is specific to this item until a second encoder board exists.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — The H1 R was computed as 23 by the harness while the PO felt 24. Which R do P1-P3 use?
  Default: R = 24 (the PO's count and the H2 mode). P1 itself re-derives R as `raw delta / D` over a slow mark-to-mark turn, which replaces felt counting.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

---

Report notes for the caller:
- I read code from `/tmp/claude-1000/s/321556320967/scratchpad/wt-main` (HEAD 1b62114). The key files are `arch/xtensa_esp32s3/hal/hal_encoder.c`, `kernel/duneos_kernel/src/drivers/input/enc_decode.c`, `kernel/duneos_kernel/src/drivers/input/drv_input.c`, `kernel/duneos_kernel/src/drivers/input/hal_encoder_fallback.c` and the IDF file `~/.espressif/v6.0.1/esp-idf/components/esp_driver_pcnt/src/pulse_cnt.c`.
- Two findings come from the raw data and the session script (`/tmp/claude-1000/s/321556320967/scratchpad/session_tembed_main.py`, `rel_window`), not from the need:
  - All three H4 windows are exactly 80 lines, and the harness has no cap. This points to `drv_input.c` dropping the newest events on a full 64-slot ring, which would invalidate H4's "net ≠ 0 = CCW loss".
  - The PCNT backend never enables pull-ups on the encoder pins, while the fallback does.
- rgkb has no note on the encoder (notes query "encoder" returned 0). The ENC-01 spec cites note n-c048e7178e0e, which I did not re-verify; the draft cites "ENC-01 AC3's pattern" instead.
