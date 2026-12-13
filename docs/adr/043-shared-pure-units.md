# ADR 043 — A compile unit may be shared by the kernel and userspace, and it lives in `lib/`

**Status:** Accepted · 2026-11-14

## Context

Two files parsed an ET_REL ELF32 header, walked the section header table and
located `.duneos_manifest`: `kernel/duneos_loader/src/elf_parse.c` and
`sdk/app/libappmeta.c`. The kernel side was extracted to be host-testable, is
covered by two host suites, a pinned malformed corpus and a libFuzzer entry
point, and was hardened three times (LEG-01, LEG-34, LEG-41). The SDK side had
hand-written field offsets, no bounds, no test and no fuzz target, and parsed
files that come off an SD card. Hardening it would have meant hardening the same
parser twice, forever.

Both were already pure C over libc with injected or local I/O, so one
implementation was reachable. What was not reachable was a **location**: the
kernel unit sat inside an ESP-IDF component, and `kernel/duneos_loader/include`
is on no app's include path; the SDK tree is built per app by `tools/dbt` and
the kernel does not consume `sdk/`. `third_party/` is reserved for git
submodules. So the shared unit had nowhere to live that both sides already
reached, and the duplication was a consequence of the tree's shape rather than
of anyone's choice.

## Decision

**A compile unit may be shared by the kernel and userspace, and such a unit
lives under `lib/<name>/`** — owned by neither side, named by both.

- **What it may depend on:** C17 and libc, and nothing else. No ESP-IDF, no
  FreeRTOS, no `soc/`, no cJSON, no kernel header, no `libdune`, no `sdk/`
  header. I/O is **injected** (a caller-supplied read callback plus the size of
  the backing store), never opened by the unit, so the kernel can back it with
  a `FILE *`, an app with an fd, and a host test with a memory buffer.
- **What it must not do:** log, allocate on anybody's behalf without saying so,
  or return anything but ADR 001's `int` — 0 on success, `-errno` on failure.
  It reports *which* check failed through an out-parameter and lets the caller
  own the diagnostic, because only the caller knows how to print one.
- **Its public header lives at `lib/<name>/include/duneos/`**, so both sides
  include it by the same `<duneos/…>` name they already use. The directory is
  what each side adds to its include path; no copy, no alias.
- **Each side compiles it in place.** The kernel's component names it in `SRCS`
  the way `duneos_loader` already names `third_party/cjson/cJSON.c`; an app
  names it in `duneos.yaml` under the `$ROOT/` source prefix `dbt` gained for
  exactly this, and `dbt` adds the unit's `include/` automatically. There is no
  static library, no archive to version, and no third build system: one source
  file, compiled twice with each side's own flags. That is also what keeps the
  unit honest — it is compiled with `-ffreestanding -nostdlib -Os` for apps and
  with ESP-IDF's kernel flags, and the host suite compiles it a third time
  under `-Wall -Wextra -Werror`.
- **It is host-tested, and both consumers are.** A unit shared by two sides with
  one test is a unit whose second consumer is untested; `tests/host` compiles
  the shipped source of the unit *and* of each consumer that is pure enough to
  link, never a copy.

**Rejected: keeping it in the kernel component and teaching `dbt` to reach
in.** Apps already consume one kernel include directory
(`kernel/duneos_kernel/include`, as `SDK_INCLUDE`), so the precedent existed
and it is the cheaper diff — the kernel's compile unit, its CMake entry, the
`tests/host` rules and the loader's measured frame table would all have been
untouched. It was rejected because it encodes the wrong ownership: a unit the
SDK is required to link is not the kernel's to move or to change. The
Product Owner chose the neutral location and accepted its cost, which is real:
the kernel's compile unit moves too, so the LEG-37 risk class (a change that
alters what a board links, or how deep it recurses) now sits on both sides, and
the move's diff had to be shown rename-pure to keep the loader's frame depth a
derivation rather than a hope.

**Rejected: `sdk/elf/`.** `$SDK/elf/elf_parse.c` works with zero tooling
change, and the kernel could pull it the way it pulls cJSON. But then the
loader's ELF reader belongs to the SDK, which is the same ownership mistake
pointing the other way, and it makes `sdk/` mean two things.

**Rejected: a second copy kept in sync by a test.** That is the debt this
closes, and the four recorded LEG-38 instances are what a synchronisation gate
is worth.

## Consequences

- `lib/elf/` is the first such unit: `elf_parse.c` plus
  `include/duneos/{elf,elf_parse,loader_limits}.h`. The kernel loader and
  `sdk/app/libappmeta.c` are its two consumers, and a pytest reading the git
  index keeps that count at two.
- A check either side had, both sides now have: `e_shentsize !=
  sizeof(elf32_shdr_t)` was enforced by the SDK and not by the kernel, so it
  moved **into** the shared unit with its own reject enumerator and corpus
  case. **A dedup must not drop a check either side had** — that is how this
  debt class is created in the first place.
- The cost is paid by the consumer with the smallest budget. The shared unit
  allocates the whole section header table where the hand-written reader read
  16 headers at a time, so the launcher's transient peak per file roughly
  doubles against its 8 KiB per-app pool (ADR 025). A unit that cannot be
  cheap on both sides is not a candidate for this ADR; this one is, and the
  figure was measured rather than assumed.
- `DUNEOS_ABI_VERSION` is unchanged. A shared compile unit is not an ABI
  surface: nothing here enters the export table, and no struct crossing the
  kernel/app boundary moved.
- `lib/st7789/` is the second such unit (DUP-02): `st7789_seq.c` plus
  `include/duneos/st7789_seq.h`. It owns the command bytes, the init sequence
  with its delays, the CASET/RASET/RAMWR window and the RGB565 byte-swap, and
  sends them through a caller-supplied `st7789_io_t` (command, data, delay).
  Its two consumers are `kernel/.../display/st7789_hw.c` (T-Embed, compiled
  under `CONFIG_DUNEOS_DRV_FB`) and `sdk/display/libst7789.c` (CardPuter, pulled
  in by the `display` capability's `driver_units`). A pytest reading the git
  index keeps the callers at those two and the command bytes defined once.
  What the two copies had diverged on, measured before the merge:

  | Aspect | `st7789_hw.c` (T-Embed) | `libst7789.c` (CardPuter) |
  | --- | --- | --- |
  | Init after SWRESET + SLPOUT (120 ms each) | `MADCTL`, `COLMOD 0x55`, `RAMCTRL {0x00,0xF0}` | `COLMOD 0x55`, `MADCTL`, no `RAMCTRL` |
  | Rest of init | `INVON`, `NORON` (10 ms), `DISPON` (10 ms) | identical |
  | Window | ROW_OFFSET to CASET when SWAP_XY, picked at compile time | same arithmetic, picked at runtime |
  | Backlight / clear | BL on before the clear; clear unguarded | BL off at open, on after the clear; clear skipped when width > 320 |

  Former sequences, by board: the T-Embed's (MADCTL, COLMOD, RAMCTRL) drove
  the T-Embed's panel and showed correct colours and orientation there; the
  CardPuter's (COLMOD, MADCTL, no RAMCTRL) did the same on the CardPuter.

  Sequence retained: the T-Embed's, for both boards. Datasheet basis, Sitronix
  ST7789V datasheet (V1.0), cited by section from the document's command
  chapter and not re-opened in this change (the file is not in the tree):
  `RAMCTRL` (B0h) is described in section 9.2 (Panel Function Command List)
  with two parameters whose reset values are `0x00` and `0xF0`, the values the
  kernel sends, and SWRESET (01h, section 9.1 System Function Command List)
  restores them, so sending them is a no-op on a freshly reset panel.
  `MADCTL` (36h) and `COLMOD` (3Ah) are two distinct registers in section 9.1;
  neither command's description makes one depend on the other, so the order
  they are written in does not change the final state. ESP-IDF's own st7789
  panel driver programs the same sequence, and it has run on the T-Embed. The
  CardPuter receives `RAMCTRL` and the MADCTL-before-COLMOD order for the
  first time: the board run (spec `Delivered when:`) is the confirmation, on
  both boards, with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed because
  the shared init adds a call frame on the boot path (LEG-37). The fallback
  if the CardPuter shows a difference is a per-board variant chosen by the
  caller. Each side keeps its own backlight ordering and clear; those involve
  GPIO and buffers, which this ADR keeps with the caller. Stricter than
  before: `st7789_seq_window()` refuses an empty rectangle with `-EINVAL`, and
  an init that fails on the transport now stops at that command instead of
  carrying on (libst7789 `open` then returns NULL).
- The next shared unit does not re-litigate where it goes. Candidates already
  visible: the app-file extension filter (`has_dap_ext()` in `launcher.c`
  versus `duneos_loader_name_is_app()`), and `third_party/cjson`'s own
  kernel-only placement.
