# ADR 048 — Which boards get BLE is decided by one measured cell

**Status:** Proposed

## Context

The "BLE scan, own-device tools" app family is listed for the CardPuter and
the T-Embed (`ROADMAP.md`, App families), but nothing in the tree has ever
started the BT controller or a host stack. The only radio cost on record is
WiFi + lwIP at ~70 KiB ([ADR 030](030-wifi-frugal-memory.md)), and the
CardPuter, with no PSRAM, already sits at break-even: about 193 KiB of heap at
boot against about 198 KiB of reservations (`docs/audit-ram-2026-06.md` §1.1).
[ADR 045](045-manifest-requires.md) gives an app a way to say it needs PSRAM
and be warned about, not hidden, on a board without it.

BLE-01 measures the cost before anything is promised:
`docs/audit-ble-cost-2026-12.md` holds the procedure, the overlay
(`sdkconfig.ble-probe`, since removed from the tree: the last commit that holds the measurement
build is `61dfe079fbd4e4171ee22272d5febe2632c7ad6b`) and a 16-row table — {BT not compiled, BT compiled but
not initialised, controller enabled, controller + NimBLE host scanning} ×
{WiFi off, WiFi associated} × {CardPuter, T-Embed} — with `internal_free` and
`internal_largest` per row. This ADR fixes, before the figures exist, how they
will be read.

## Decision

**The rule is bound to one cell: CardPuter, "controller + NimBLE scanning",
"WiFi associated" (row 8 of the results table).**

- **Every board** if and only if, in that cell, `internal_free` ≥ 56,320 B
  (55 KiB) **and** `internal_largest` ≥ 16,384 B (16 KiB).
- **PSRAM-gated via REQ-01** otherwise, including when the cell holds an
  error name instead of two numbers (an init call failed, or the probe's
  pre-flight refused to start the state).

The two thresholds are the WiFi bring-up watermarks `duneos_wifi_init()`
already demands (`drv_wifi.c`, `WIFI_INIT_MIN_FREE_INTERNAL` and
`WIFI_INIT_MIN_LARGEST_BLOCK`): with BLE scanning and WiFi associated, the
no-PSRAM board must keep the headroom it already insists on before it lets
WiFi start. That cell is the worst case the family meets on the smallest
board; the T-Embed has PSRAM, so its rows inform but do not decide. Its
figures are measured with the ESP-IDF default allocation, as internal heap.

**How an app declares its need, per outcome:**

| Outcome | Declaration in the app's `duneos.yaml` |
| --- | --- |
| Every board | no marker |
| PSRAM-gated | `requires: { psram: true }` ([ADR 045](045-manifest-requires.md)) |

No `ble` capability token is introduced by this ADR: no board declares BLE in
`board.yaml`, and adding one belongs to the BLE driver work (6bis.5), not to
the measurement.

## Consequences

- AC9 of `specs/SPEC-ble-01-measure-ble-cost.md` fills the table on both
  boards, with the commit measured; this ADR then moves to Accepted with the
  outcome the rule produces, and the App-families row follows it.
- The static-image rows of the record show what compiling BT in costs every
  board even when BLE never starts; whatever the outcome, BT stays out of the
  default build until a BLE driver needs it.
- If the rule says PSRAM-gated, the CardPuter keeps the app (ADR 045 warns,
  never hides) and the launcher asks "run anyway?".

## Alternatives

- **Decide from the T-Embed or from an average.** Rejected: the family is
  promised on the CardPuter, and an average hides the board that fails.
- **A margin above the WiFi watermarks.** Rejected for now: no other figure in
  the tree defines a safe floor, and inventing one makes the rule arguable
  after the fact.
- **Levers before deciding.** NimBLE allocation moved to SPIRAM (T-Embed only)
  and frugal controller/host settings in the style of ADR 030 may move the
  decisive cell. They are follow-up work, measured with the same probe, and
  re-applying this rule to new figures is how they would change the outcome.
