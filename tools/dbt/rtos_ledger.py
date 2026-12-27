"""What still calls FreeRTOS in an image that runs on DuneOS's own scheduler.

platform/esp_idf/sched/ledger.yaml lists, for each library of the image, the calls of FreeRTOS's API that the adapter
answers for it and what will replace them. The build compares the linked image with it: a call that is not in the ledger
is refused, so the list only gets shorter. The count is printed by every build of the variant.
"""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

LEDGER = "platform/esp_idf/sched/ledger.yaml"
ADAPTER = "libfreertos.a"
# Not FreeRTOS's API: DuneOS's own names in the adapter's library, and the two functions of an application's start,
# which ESP-IDF's start-up code calls whatever the system.
OWN = re.compile(r"^(dsched_|osal_|rtos_|boot_guard_|__wrap_|esp_startup_start_app|start_cpu|\.|_L)")

_SECTION = re.compile(r"^ (\.?[\w.$*]+)(?:\s*\n)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (\S+)$", re.MULTILINE)
_MEMBER = re.compile(r"(.*\.a)\((.*)\)$")


def kept_sections(map_text: str) -> dict[str, dict[str, set[str]]]:
    """archive -> member -> the sections of it that are in the image."""
    kept: dict[str, dict[str, set[str]]] = {}
    body = map_text[map_text.index("Linker script and memory map"):]
    for sec, addr, size, obj in _SECTION.findall(body):
        member = _MEMBER.match(obj)
        if member and int(addr, 16) and int(size, 16):
            kept.setdefault(member[1], {}).setdefault(member[2], set()).add(sec)
    return kept


def relocated_names(objdump_r: str, members: dict[str, set[str]], names: set[str]) -> set[str]:
    """The names that the kept sections of an archive refer to."""
    used: set[str] = set()
    member = section = ""
    for line in objdump_r.splitlines():
        if "file format" in line:
            member = line.split(":", 1)[0]
        elif line.startswith("RELOCATION RECORDS FOR ["):
            section = line[line.index("[") + 1:line.index("]")]
        else:
            part = line.split()
            if len(part) == 3 and part[1].startswith("R_"):
                name = re.split(r"[+-]0x", part[2])[0]
                if name in names and members.get(member, set()) & {section, section.replace(".literal", ".text")}:
                    used.add(name)
    return used


def callers(build_dir: Path, bindir_prefix: str) -> dict[str, set[str]]:
    """library -> the calls of FreeRTOS's API that its linked code makes."""
    def run(tool: str, *args: str) -> str:
        return subprocess.run([bindir_prefix + tool, *args], capture_output=True, text=True, check=True).stdout

    kept = kept_sections(next(build_dir.glob("*.map")).read_text(encoding="utf-8", errors="replace"))
    paths = {a: (Path(a) if Path(a).is_absolute() else build_dir / a) for a in kept}
    adapter = next(p for p in paths.values() if p.name == ADAPTER)
    names = {line.split()[-1] for line in run("nm", "-g", "--defined-only", str(adapter)).splitlines()
             if len(line.split()) == 3}
    names = {n for n in names if not OWN.match(n)}
    out: dict[str, set[str]] = {}
    for archive, members in kept.items():
        path = paths[archive]
        if path.name == ADAPTER:
            continue
        undefined = {line.split()[-1] for line in run("nm", "-u", str(path)).splitlines() if line.split()}
        if undefined & names:
            used = relocated_names(run("objdump", "-r", str(path)), members, names)
            if used:
                out[path.name] = used
    return out


def load(path: Path) -> dict[str, set[str]]:
    import yaml
    data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    return {lib: set(row["calls"]) for lib, row in data["callers"].items()}


def compare(found: dict[str, set[str]], ledger: dict[str, set[str]]) -> list[str]:
    """The calls of the image that the ledger does not have."""
    return [f"{lib} calls {name}" for lib in sorted(found) for name in sorted(found[lib] - ledger.get(lib, set()))]


def summary(found: dict[str, set[str]]) -> str:
    symbols = set().union(*found.values()) if found else set()
    return f"FreeRTOS calls still answered: {len(symbols)}, for {len(found)} libraries ({LEDGER})"
