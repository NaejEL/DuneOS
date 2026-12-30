"""
sdkconfig_check — refuse a build whose cached sdkconfig contradicts the sources.

ESP-IDF applies an `SDKCONFIG_DEFAULTS` file only to symbols **not already
present** in a build directory's `sdkconfig`. A build dir configured before one
of those files changed therefore keeps its old values, reconfigures with exit 0
and prints "Defaults policy: sdkconfig" — the new declaration is read and
discarded in silence.

That is not cosmetic drift. SPEC-leg-37 raised the CardPuter's main-task stack
from ESP-IDF's 3584 B default to a measured 4608 B because 3584 B overflowed into
the heap and bricked the board, and turned on the stack watchpoint so the next
overflow is named. A build dir predating either change flashes 3584 B with the
watchpoint off — the exact configuration the change closes, with nothing on
stderr. So the declared sources are the truth and a disagreement is refused here
rather than found on hardware.

Both layers CMakeLists.txt passes as SDKCONFIG_DEFAULTS are checked, in the same
order it lists them (the board fragment overrides the root defaults):

    sdkconfig.defaults                    project-wide POLICY   (ADR 040)
    boards/<board>/sdkconfig.board        per-board MEASUREMENT (ADR 040)

Only genuine contradictions are reported. A symbol a source declares but the
build sdkconfig does not carry at all is left alone: Kconfig legitimately drops a
symbol whose dependencies are unmet, and turning that into a refusal would block
the build instead of protecting the board.

The mirror case — a symbol the sources stopped declaring — is caught only inside
the CONFIG_DUNEOS_DRV_* namespace, which bspgen owns end to end. LEG-32 withdrew
CONFIG_DUNEOS_DRV_LOGIC from seven boards; walking the declared symbols cannot
see that, because the symbol is no longer among them, and the build dir would
have gone on linking the driver.

It is also caught for the choices of board.yaml's speed keys (flash_read, flash_mhz,
optimize, asserts): taking a key away must take the board back to ESP-IDF's default.
"""
from pathlib import Path

from . import board_facts
from .constants import DUNEOS_ROOT

# "n" and an absent-because-unset symbol are the same statement in Kconfig, and
# a source fragment writes the first form while a generated sdkconfig writes the
# second. Normalise, or every `CONFIG_SPIRAM=n` reads as a conflict.
NOT_SET = "n"


def parse_sdkconfig(text: str) -> dict:
    """Symbol -> value for one Kconfig file (source fragment or built sdkconfig)."""
    out: dict[str, str] = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#"):
            body = line.lstrip("#").strip()
            if body.startswith("CONFIG_") and body.endswith("is not set"):
                out[body[: -len("is not set")].strip()] = NOT_SET
            continue
        if not line.startswith("CONFIG_") or "=" not in line:
            continue
        sym, _, val = line.partition("=")
        val = val.strip()
        out[sym.strip()] = NOT_SET if val == "n" else val
    return out


def find_conflicts(declared: dict, effective: dict) -> list:
    """(symbol, declared, effective) triples the build dir would silently keep."""
    conflicts = []
    for sym, want in declared.items():
        if sym not in effective:
            continue
        got = effective[sym]
        if got != want:
            conflicts.append((sym, want, got))
    return sorted(conflicts)


# Every optional driver is `default n` in kernel/duneos_kernel/Kconfig and the
# four platform ones are emitted for every board, so a driver symbol sitting at
# y that no source declares can only have come from an older fragment.
DRIVER_PREFIX = "CONFIG_DUNEOS_DRV_"


def find_withdrawn(declared: dict, effective: dict) -> list:
    """(symbol, n, y) for drivers a build dir keeps that the board dropped."""
    return sorted((sym, NOT_SET, val) for sym, val in effective.items()
                  if sym.startswith(DRIVER_PREFIX) and val == "y"
                  and sym not in declared)


def find_left_choices(declared: dict, text: str) -> list:
    """(symbol, n, y) for the speed keys' choices a build dir keeps once the key is gone.
    ESP-IDF marks the values it chose itself with a `# default:` line above."""
    choices = {sym for values in board_facts.SPEED_CHOICES.values() for sym in values.values()}
    lines = [line.strip() for line in text.splitlines()]
    kept = {line[:-2] for before, line in zip([""] + lines, lines)
            if line.endswith("=y") and before != "# default:"}
    return sorted((sym, NOT_SET, "y") for sym in choices & kept if sym not in declared)


def declared_config(sources) -> dict:
    """Merge SDKCONFIG_DEFAULTS sources in CMake order — later wins."""
    merged: dict[str, str] = {}
    for path in sources:
        path = Path(path)
        if path.exists():
            merged.update(parse_sdkconfig(path.read_text(encoding="utf-8")))
    return merged


def default_sources(board: str, extra_sources=()) -> list:
    """The SDKCONFIG_DEFAULTS list CMakeLists.txt builds, in its order.

    `extra_sources` are the opt-in overlays CMakeLists.txt appends after the
    board fragment (kconfig/sdkconfig.no-psram-exec), named by the caller that enables them.
    """
    return [DUNEOS_ROOT / "sdkconfig.defaults",
            DUNEOS_ROOT / "boards" / board / "sdkconfig.board",
            *extra_sources]


def format_conflicts(conflicts: list, sdkconfig: Path, sources) -> str:
    named = "\n".join(f"    {Path(s)}" for s in sources)
    lines = [
        f"ERROR: the cached Kconfig in {sdkconfig} contradicts what this board declares.",
        "",
        "Declared by:",
        named,
        "",
        "ESP-IDF only applies a default for a symbol that is not already present in",
        "the build directory's sdkconfig, so these values would be kept as they are",
        "and built or flashed, with no warning:",
        "",
    ]
    for sym, want, got in conflicts:
        lines.append(f"  {sym}")
        lines.append(f"      declared: {want}")
        lines.append(f"      stale in the build directory: {got}")
    lines += [
        "",
        "Discard this board's cached config, then build again:",
        f"    rm {sdkconfig}",
        "  or remove its whole build directory:",
        f"    rm -rf {Path(sdkconfig).parent}",
    ]
    return "\n".join(lines)


def check_build_sdkconfig(board: str, sdkconfig, extra_sources=()) -> list:
    """Conflicts between what the board declares and a build dir's sdkconfig.

    Returns [] when the build dir is clean or not yet configured — a first build
    has no cached sdkconfig and nothing to contradict.
    """
    sdkconfig = Path(sdkconfig)
    if not sdkconfig.exists():
        return []
    declared = declared_config(default_sources(board, extra_sources))
    if not declared:
        return []
    text = sdkconfig.read_text(encoding="utf-8")
    effective = parse_sdkconfig(text)
    return sorted(find_conflicts(declared, effective)
                  + find_withdrawn(declared, effective)
                  + find_left_choices(declared, text))


def enforce(board: str, sdkconfig, printer=print, extra_sources=()) -> None:
    """Abort the run when the build dir would silently keep a stale value."""
    conflicts = check_build_sdkconfig(board, sdkconfig, extra_sources)
    if not conflicts:
        return
    printer(format_conflicts(conflicts, Path(sdkconfig),
                             default_sources(board, extra_sources)))
    raise SystemExit(1)
