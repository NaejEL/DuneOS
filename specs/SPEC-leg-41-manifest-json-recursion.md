# LEG-41 — Unbounded cJSON recursion parses attacker-controlled manifests on the boot stack
Status: DELIVERED

## Context

Found 2026-09-06 during the SPEC-leg-05 verification, by a reviewer chasing a
wrong number in a stack-depth comment. It is not a LEG-05 regression — the code
path is unchanged and predates the split.

`duneos_loader_load()` parses each `.dap`'s embedded `.duneos_manifest` JSON with
`cJSON_ParseWithLength()` (`loader.c:1124`). cJSON's descent is mutually
recursive — `parse_value -> parse_object/parse_array -> parse_value` — and the
vendored copy caps nesting at `CJSON_NESTING_LIMIT`, **1000**
(`third_party/cjson/cJSON.h:137`).

Frame sizes, measured with `xtensa-esp32s3-elf-objdump` on the built
`cJSON.c.obj` (`entry a1, N` immediate, so windowed-register save area included):

| frame | bytes |
| --- | --- |
| `parse_value` | 32 |
| `parse_object` | 32 |
| `parse_array` | 32 |
| `parse_string` | 48 |

So **~64 B of stack per nesting level**, and cJSON will happily take 1000 of
them — about **64 KiB**.

**480 B is the floor, not the one-nesting-level case.** A manifest *is* a JSON
object, so `cJSON_ParseWithLength(32) + cJSON_ParseWithLengthOpts(80) +
parse_value(32) + parse_object(32) + parse_value(32) + parse_string(48)` is
unavoidable — that chain sums to 256 B — so even a flat `{"name":"x"}` reaches
`load(160) + extract_manifest(64) + 256 = 480 B` on this path. Every further
nesting level adds 64 B on top of that, with no bound below 1000.

The boot scan parses the manifest of **every** `.dap` it finds, on `main_task`.
Three boots were measured on the m5stack-cardputer (2026-09-06), leaving
924 / 860 / 844 B free; the budget is the **worst** of them. `main_task`'s real
stack is 5120 B (`ESP_TASK_MAIN_STACK` = the board's 4608 B Kconfig value plus
the 512 B `TASK_EXTRA_STACK_SIZE` of this picolibc build), so the worst peak is
**4276 B of 5120 B, leaving 844 B raw and 784 B after the 60 B end-of-stack
watchpoint**. At 64 B per level, roughly **12 further nesting levels consume the
entire margin** — and that is on top of the 480 B floor above, not instead of it.

The manifest is file content: a `.dap` on the SD card, which any user can drop
there and which the boot scan opens without the file having been run. This is
therefore an unbounded, file-driven stack descent on the boot path.

**This is the LEG-37 failure mode exactly** — an overflow of `main_task` runs
into the adjacent heap and surfaces as TLSF free-list corruption and a watchdog
reboot loop thousands of instructions later, never as a stack report. The
difference is that LEG-37 needed a careless refactor and this needs a file.

`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` (`sdkconfig.defaults:57`) is armed, so
the failure should now name itself rather than corrupting silently — that is
mitigation of the symptom, not of the cause.

## Scope

Bound the manifest parse so that no file content can drive the boot stack past
a known ceiling.

**Direction chosen by the Product Owner (2026-09-06): a pre-parse depth check we
own.** The `.duneos_manifest` bytes are scanned by our own non-recursive,
constant-stack pass *before* `cJSON_ParseWithLength()` is ever called; a manifest
whose nesting exceeds the derived limit is rejected there, with a named reason,
having spent no descent at all. This satisfies "before the recursion" literally,
and it survives a cJSON submodule update, unlike a patch to `cJSON.h`.

A `-DCJSON_NESTING_LIMIT=` in the component's build definition MAY be added as a
second line of defence, but it is not the primary mechanism and must not be the
thing the acceptance criteria rest on.

Explicitly not chosen: moving the parse off `main_task` (leaves the recursion
itself unbounded and adds a task to the boot path).

## Acceptance criteria

- [x] A `.dap` whose manifest nests deeper than the chosen limit is REJECTED with
      a named reason, not parsed.
- [x] The rejection happens before the recursion, not by surviving it.
- [x] The limit is derived from a stated stack budget, and the derivation is
      written down where the next person will find it.
- [x] A host corpus case pins it: a deeply nested manifest must fail the parse,
      and the case must fail loudly if the bound is removed (mutation-tested).
- [x] All 57 real `apps/**/build/app.elf` manifests still parse — the bound must
      not reject legitimate output.
- [x] `main_task` peak on the cardputer is re-measured with the fix and reported
      as a number. **Measured 2026-09-07 on the m5stack-cardputer**, kernel flashed
      from `af71741`, three boots read with `free` at the DuneOS shell:
      **860 / 860 / 908 B free**, so the worst case is **peak 4260 B of 5120,
      860 B free, 800 B after the 60 B end-of-stack watchpoint**.
      Baseline without the fix (LEG-05, three boots): 924 / 860 / 844 B free,
      worst case peak 4276 B / 844 B free / 784 B usable.
      **The worst-case margin is unchanged.** The 16 B difference is boot-to-boot
      variance, not a gain attributable to this change — the derivation predicts
      no change, because the depth-4 bound holds the manifest chain at or below
      the pre-existing 672 B fixed-depth maximum, so it consumes none of the
      margin. Measured, not predicted.

## Out of scope

Replacing cJSON; the loader split (LEG-05); hardening other cJSON call sites
unless they are also on the boot path.

## Risks

Lowering a vendored library's compile-time limit must be done where it survives
a submodule update — a patch to `cJSON.h` in `third_party/` would be lost. Prefer
a `-DCJSON_NESTING_LIMIT=` in the component's build definition, or a pre-parse
check we own.

## Roadmap record

Moved from `ROADMAP.md`, where the table row keeps its first sentence. Nothing was removed.

### LEG-41

**Status (full text)**

**DONE** — `duneos_manifest_scan_depth()` walks the raw section bytes in one loop with four scalar locals: no recursion, no VLA, no callee, verified a **32 B leaf** in the linked image (`entry a1, 32`, and `objdump -r` shows only self-referential branches). It gates `extract_manifest()` above the only `cJSON_ParseWithLength()` call site in the firmware, so an over-nested manifest is refused **having spent no descent at all** — rejected before the recursion, not by surviving it. **The limit is 4, derived and not picked**: the chain is `416 + 64n` B, held at or below the **672 B fixed-depth maximum** that already binds this path (38cb7ef); `416 + 64*5 = 736 > 672` is why it is not 5. Real manifests reach depth 3 — one level of headroom, and all 57 built `.duneos_manifest` sections still parse. Rejection is `ESP_ERR_INVALID_SIZE` with a named reason, placed **before** the pre-existing "parse error — boot with defaults; return ESP_OK" branch, so `duneos_loader_load` fails the load and `duneos_loader_scan` skips the `.dap`: a hostile manifest cannot slip through as an app carrying default permissions. `CJSON_NESTING_LIMIT=16` is set in the component's `target_compile_definitions`, not patched into `third_party/cjson`, so a submodule update cannot silently drop it — a second net, not the mechanism. Mutation-verified two ways (raising the constant; widening the comparison), each failing the host suite at exit 2, and the host case asserts stock cJSON *accepts* the depth-64 blob the bound rejects, so it is provably about the bound. A differential fuzz against stock cJSON and an ASan/UBSan run on non-NUL-terminated buffers were done in the authoring session and found nothing, but neither harness is in the tree — not reproducible from the repo. **Measured on hardware 2026-09-07**, three boots: 860/860/908 B free, worst case **peak 4260 B of 5120, 860 B free, 800 B after the watchpoint**, against a 4276 B / 844 B / 784 B baseline — the **worst-case margin is unchanged**, as the derivation predicted, the 16 B being boot-to-boot variance rather than a gain

**Finding (full text)**

**Unbounded cJSON recursion on the boot stack, driven by file content.** `loader.c:1124` parses each `.dap`'s embedded manifest with `cJSON_ParseWithLength()`; cJSON's `parse_value -> parse_object -> parse_value` descent is mutually recursive at **~64 B per nesting level** (measured by objdump: `parse_value` 32 B, `parse_object`/`parse_array` 32 B, `parse_string` 48 B) and `CJSON_NESTING_LIMIT` is **1000** (`third_party/cjson/cJSON.h:137`) — about 64 KiB. The boot scan parses the manifest of every `.dap` it finds, on `main_task`, whose worst measured peak is **4276 B of 5120 B (844 B free, 784 B after the 60 B watchpoint)**: roughly **12 further nesting levels consume the whole margin** — and 480 B of that descent is the *floor*, not the one-level case, since a manifest is itself an object and even a flat one pays it. The manifest is a file anyone can drop on the SD card, opened by the scan without ever being run. **Same failure mode as LEG-37** — overflow into the adjacent heap, TLSF corruption, watchdog loop, never a stack report — but reached by a file instead of a refactor. Found 2026-09-06 by a reviewer chasing a wrong figure in the LEG-05 stack ledger; **not a LEG-05 regression**, the path predates the split

