Status: DELIVERED
Blocking questions: none
Files scope: sdk/net/known_yaml.c, sdk/net/include/duneos/known_yaml.h, apps/user/wifi/wifi.c, apps/system/bin/iw/iw.c, tests/host/test_known_yaml.c, tests/host/known_yaml_cases.h, tests/host/Makefile, tools/dbt/tests/test_gates_cover.py, docs/adr/044-daemon-control-plane.md, ROADMAP.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: none
Priority: 3

# SPEC — DUP-05: one known.yaml writer in the SDK

## Context

ROADMAP.md line 654 (DUP-05) lists `apps/user/wifi/wifi.c` and `apps/system/bin/iw/iw.c` as a duplicated pair that has diverged on how they write `known.yaml`. Lines 660-661 say why: `sdk/net/known_yaml.c` has `parse`/`read`/`load`/`merge_legacy` and the DATA-02 store helpers (`known_yaml_store_locate/lookup/read/write/load`, which wrap `duneos_data_path` and `duneos_data_path_lookup` for `/data/wifi/known.yaml` with the `/etc/wifi/known.yaml` seed). It has **no serializer**, so each writer rolled its own.

Readers today, all through the shared SDK parser (LEG-18, gated by `tools/dbt/tests/test_gates_cover.py`):
- `apps/system/wifi_daemon/wifi_daemon.c:84-92`: `known_yaml_store_lookup` + `known_yaml_store_load` + `known_yaml_merge_legacy`.
- `apps/user/settings/settings.c:145-156`: `known_yaml_store_lookup` + `known_yaml_read` + `known_yaml_parse` into heap scratch.
- `wifi.c:136-141` `load_known`: `known_yaml_store_locate` + `known_yaml_store_load`.
- `iw.c:163-170`: `known_yaml_read` over `known_yaml_store_read` order, then `known_yaml_parse` in place.

The grammar is defined in `sdk/net/include/duneos/known_yaml.h:4-18`. Values are trimmed of whitespace and of **one** pair of surrounding double quotes. There is no escape mechanism, and over-long values are truncated on read.

How the two writers differ today (the substance of DUP-05):

| Aspect | `iw.c:150-195` `update_known` | `wifi.c:151-165` `save_known` (+ `set_known` `:167`, `remove_known` `:180`) |
| --- | --- | --- |
| Output format | `"networks:\n"` then `"  - ssid: %s\n    psk: %s\n"`, empty psk written as `""` | byte-identical format |
| Where it formats | the whole file into one `KNOWN_YAML_BUF_SIZE` (2048) buffer before opening (same frame buffer reused from the read, because iw runs captured on the shell's stack) | straight to the fd via `dprintf` (libdune, 256 B `vsnprintf` per line, `libdune_fs.c:115`) |
| Overflow | `o >= sizeof(fbuf)` → `-ENOSPC` **before** `open`, so the file is untouched | no bound and no detection |
| Truncation timing | `O_TRUNC` only after the full content is known to fit | `O_TRUNC` first, then N unchecked writes, so a mid-way failure leaves an empty or partial file and the network list is lost |
| Write errors | short `write` → `-EIO` | every `dprintf` result ignored, `close` ignored, returns 0 once `open` succeeded, so the UI shows the save as successful |
| 17th network | `-ENOSPC` (`iw.c:176`) | `-ENOSPC` (`wifi.c:172`), same |
| Field length | ssid > 32 refused at `cmd_join` (`iw.c:199`); psk silently cut to 64 chars by `snprintf` | ssid from scan (≤ 32); psk prompt caps at 63; `snprintf` would silently cut |
| Forget | not offered | `remove_known` rewrites without the entry |
| Special characters | not handled: an ssid or psk with leading/trailing spaces, or one wrapped in `"…"`, does not round-trip; one containing `\n` injects lines into the file | same |

Retained behaviour (the "stricter" one, iw's): build the complete content first, refuse with `-ENOSPC` without touching the file, and report a short write as `-EIO`. Q1 lets the PO override this.

Arithmetic the tests must pin: at the current caps (16 entries, ssid 32, psk 64), the unquoted file maxes at 10 + 16 × 117 = 1882 B, so iw's buffer overflow is unreachable today. With quoting it grows by at most 4 B per entry (1946 B), which still fits the 2047 B the readers read. The overflow path is still pinned by a test, because the caps are macros that can move.

## Scope

1. `sdk/net/known_yaml.c` / `known_yaml.h` gain:
   - a **pure serializer**: entries in, bytes in a caller-supplied buffer out, or a negative errno. It does no I/O, so the host suite can test it without a filesystem.
   - a **store-level save** used by both apps: locate the store, refuse per `known_yaml_store_write`, serialize, then open/truncate/write.
   The header comment documents the write rules: format, quoting, overflow, refusals.
2. `iw.c` `update_known` and `wifi.c` `save_known` stop formatting the file themselves and call the SDK writer. `wifi.c` keeps its add/update/forget logic. `iw` keeps `join`.
3. Host tests in `tests/host/test_known_yaml.c` (and `known_yaml_cases.h` if useful) for the serializer.
4. A git-index gate in `tools/dbt/tests/test_gates_cover.py` asserting a single writer.
5. Docs in the same change:
   - the DUP-05 row in `ROADMAP.md` and the paragraph at `:660-661`;
   - `docs/adr/044-daemon-control-plane.md:25`, which cites `wifi.c:139-157` and `iw.c:188-194` as the writers. Point it at the SDK writer. Leave the `:69` "no lock" debt line as it is.

## Acceptance criteria

- [ ] AC1 — Exactly one tracked `.c` file emits the entry format. The `test_gates_cover.py` gate (new test, e.g. `test_only_one_file_writes_the_known_yaml_grammar`) reads the git index (not the working tree) and asserts that the set of tracked `.c` files containing a `"- ssid:` string literal used as a **format** (distinct from the existing `_PARSES_SSID` `strncmp` pattern) is exactly `["sdk/net/known_yaml.c"]`. Verified by `python -m pytest tools/dbt/tests/test_gates_cover.py -q` passing after `git add`, and failing when the format string is reintroduced into `iw.c`. The second half is shown once in the PR description.
- [ ] AC2 — Neither `apps/user/wifi/wifi.c` nor `apps/system/bin/iw/iw.c` contains `"networks:` or a call to `dprintf`/`write` on the known.yaml fd. `grep -n 'networks:' apps/user/wifi/wifi.c apps/system/bin/iw/iw.c` returns nothing.
- [ ] AC3 — Round-trip. A host test serializes a set of entries, writes the bytes to a temp file under the test's tmp dir, and reads them back through `known_yaml_load`. It checks the same count and byte-identical ssid/psk per entry for: plain values, the empty psk, a 32-char ssid with a 64-char psk, and 1, 2 and `KNOWN_YAML_MAX_NETS` entries. Verified by `make -C tests/host test` exiting 0 with the new test function run (name listed in `main()`).
- [ ] AC4 — Quoting. A host test round-trips, byte-identical, ssids and psks that are each:
  - leading-space, trailing-space and all-spaces;
  - wrapped in double quotes (`"x"`), or equal to `""` or a lone `"`;
  - containing an inner `"`, `#`, `:` or `- ssid:`.

  All pass through serialize → `known_yaml_parse`. Same verification as AC3.
- [ ] AC5 — Unrepresentable values are refused. A value containing `\n` or `\r` makes the serializer return `-EINVAL`, and the store-level save leaves an existing file byte-identical. The host test compares file content before and after. Same verification as AC3.
- [ ] AC6 — Overflow. For a destination buffer too small for the content (tested at several sizes, including one byte short of the exact need), the serializer returns `-ENOSPC`. It writes nothing past the buffer: a guard byte after the buffer stays intact, as in `test_buffer_bound_and_truncation`. A save that overflows leaves the existing file byte-identical. With the exact needed size, the serializer succeeds. Same verification as AC3.
- [ ] AC7 — Max-size fits the reader. A host test serializes `KNOWN_YAML_MAX_NETS` entries, each at maximum ssid and psk length and needing quotes. It asserts that the byte count is ≤ `KNOWN_YAML_BUF_SIZE - 1` and that `known_yaml_load` returns all of them intact. This pins the 1946 B / 2047 B margin against future cap changes. Same verification as AC3.
- [ ] AC8 — Over-long field. An ssid longer than 32 chars or a psk longer than 64 chars is handled per Q3's answer (default: `-EINVAL`, file untouched), covered by a host test. Same verification as AC3.
- [ ] AC9 — Output stability. For values that need no quoting, the serializer's output is byte-identical to today's (`networks:\n  - ssid: <s>\n    psk: <p>\n`, empty psk as `""`). A host test compares against a literal string. Same verification as AC3.
- [ ] AC10 — Error propagation in the wifi app. `save_known` (or its replacement) returns the SDK writer's negative errno on a refused locate, overflow, open failure or short write, so `note_save` shows "Not saved: …". Verified by code inspection in review: no path returns 0 after a failed write. The behaviour is also covered at the SDK level by AC5/AC6.
- [ ] AC11 — Stack budget (LEG-37). iw is captured on the shell's stack, and the wifi app's spawned stack already carries `known_yaml_load`'s 2 KiB. The PR records the `entry a1, N` frame size of iw's known.yaml update path and of wifi's save path, before and after, from `xtensa-esp32s3-elf-objdump -d` of the built objects. After must be ≤ before, plus 32 B, for each. A breach needs a stated justification in the PR.
- [ ] AC12 — Builds. `python tools/dbt.py buildall` succeeds, with no new warning in `iw`, `wifi`, `wifi_daemon` or `settings`. No file under `kernel/`, `arch/`, `main/` or `abi.h` changes (`git diff --stat`), so `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC13 — Suites green. `make -C tests/host test` and `python -m pytest tools/dbt/tests -q` both pass after `git add`. No new test reads a gitignored path (the root `conftest.py` enforces this) or invokes `tools/dbt.py` (it enters through `dbt.cli.main()` if it needs the CLI at all).
- [ ] AC14 — Docs:
  - the ROADMAP DUP-05 row's Status cell names this spec and the host/build state;
  - the `ROADMAP.md:660-661` paragraph no longer says the SDK has no writer;
  - ADR 044 line 25 cites the SDK writer instead of `wifi.c`/`iw.c` line numbers.

  Verified by reading the three spots in the diff.

## Out of scope

- The parser's grammar and read-side behaviour (`known_yaml_parse`, `known_yaml_read`, `merge_legacy`, the store lookup and read order): it stays unchanged, and the existing `test_known_yaml` cases stay green unmodified.
- wifi_daemon and settings code: they are readers only. No edit is expected.
- Locking between concurrent writers (ADR 044 debt "`wifi` and `iw` rewrite `known.yaml` with no lock").
- Atomic replace through temp file + `rename` (see Q4).
- A new `iw forget` verb (see Q2).
- Full-YAML validity of the file, escape sequences, and non-UTF-8 or NUL bytes in SSIDs.
- Raising `KNOWN_YAML_MAX_NETS`, `KNOWN_YAML_SSID_CAP`, `KNOWN_YAML_PSK_CAP` or `KNOWN_YAML_BUF_SIZE`.
- Kernel, HAL, ABI, bspgen-generated files and board YAMLs.

## Risks

- **Stack (LEG-37).** iw runs captured on the shell task. The writer must reuse the caller's buffer rather than add a second 2 KiB frame, and a call frame added on the iw path can overflow the shell stack with symptoms far from the cause. AC11 measures it, and the Delivered-when run exercises it on the board.
- **wifi app memory.** It is spawned with `heap_size: 8192` and static `s_known` (16 × 98 B). A 2 KiB serialize buffer placed in BSS, heap or stack competes with an 8 KiB pool or the task stack. Its placement must be stated in the PR.
- **Behaviour change visible to users.** A wifi save that failed silently now shows "Not saved". A psk over 64 chars typed to `iw` is now refused instead of truncated (default Q3).
- **Quoting changes bytes on disk** for values that need it. Old files still read correctly, since the parser accepts both forms. A user or tool reading the file with a real YAML parser may read a quoted value with inner quotes differently. No such reader exists in the tree today (grep of `tools/`), so this is an accepted risk.
- **Gate false positives.** AC1's regex must not match the existing parse sites or the test case literals in `tests/host/known_yaml_cases.h`. Scope it to `.c` files outside `tests/`, as the existing gate does.
- **LEG-38 / commit-before-measure.** The gate reads the git index, so it must be run after `git add`.

## Open questions

- Q1 — Which overflow and failure behaviour wins? (a) iw's: format everything first, `-ENOSPC` without touching the file, short write → `-EIO`. (b) wifi's: truncate then stream, errors ignored. (c) iw's plus a check on `close`.
  Default: (a), plus the `close` return checked as `-EIO` (c). This is the stricter behaviour the ROADMAP row points at, and the only one that cannot lose the existing list on failure.
  Answer: default.
- Q2 — The requested hardware run says "add/forget … with `iw`", but `iw` has no forget verb (`iw.c:30` USAGE: `scan | status | join | disconnect | reconnect`). Add `iw forget <ssid>`, or not?
  Default: no new verb. DUP-05 is a dedup, not a feature. The Delivered-when run adds through `iw join` and adds/forgets through the wifi app. If the PO wants `iw forget`, it gets its own row.
  Answer: no new verb; `iw forget` goes to the backlog (owner 2026-12-13)
- Q3 — An over-long ssid (> 32) or psk (> 64): (a) refuse with `-EINVAL`, (b) truncate silently as both writers do today.
  Default: (a). A truncated psk is a credential that can never connect, and the save would report success. iw already refuses an over-long ssid at `cmd_join`.
  Answer: (a) refuse with -EINVAL (owner 2026-12-13)
- Q4 — Write with `O_TRUNC` in place (today's behaviour), or to a temp file + `rename` for atomicity against power loss?
  Default: keep `O_TRUNC` + a single write. This preserves current semantics and adds no extra LittleFS file or path in the `/data/wifi` directory. Atomic replace can be a later row together with the ADR 044 lock debt.
  Answer: default.
- Q5 — Quoting rule: (a) quote a value only when it would not round-trip unquoted (empty; first or last char whitespace or `"`), (b) always quote.
  Default: (a). Ordinary values stay byte-identical to today's files (AC9) and to the board-provisioned seeds, and the file stays as readable as before.
  Answer: default.
- Q6 — Should the SDK also own the read-modify-write (look up by ssid, add/update/remove, `-ENOSPC` at 16), or only serialize and save a caller-built array?
  Default: serialize and save only. The two apps' list handling does not diverge (both `-ENOSPC` at `KNOWN_YAML_MAX_NETS`) and is not what DUP-05 lists. The Builder may move it if that reduces code without growing iw's frame (AC11).
  Answer: default.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — on an m5stack-cardputer with /data mounted, after flashing the new iw and wifi, (1) `iw join <ssid> <psk>` adds a network, (2) the wifi app lists that network as known and joins it with no psk prompt, (3) the wifi app adds a second network, then Forgets one of the two, (4) after a reboot, `cat /data/wifi/known.yaml` shows exactly the expected entries, and wifi_daemon reports `connected` to a remaining entry with no user action. Settings' "known" count must match. The run is recorded in the DUP-05 ROADMAP row with the date and board.
