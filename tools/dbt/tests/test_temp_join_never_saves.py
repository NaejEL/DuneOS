"""A temporary join never reaches the saved-networks writers.

`iw dev wlan0 connect` and the daemon's `JOINTEMP` are session-only: from `cmd_join_temp` in each of
`wpa_supplicant` and `iw`, no call chain through the unit's own functions reaches `known_yaml_save`
or `known_yaml_store_write`. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

WRITERS = ("known_yaml_save", "known_yaml_store_write")

UNITS = {
    "wpa_supplicant": ("apps/system/wpa_supplicant/wpa_supplicant.c", "apps/system/wpa_supplicant/wifi_policy.c"),
    "iw": ("apps/system/bin/iw/iw.c", "apps/system/bin/iw/iw_cli.c"),
}

_DEF = re.compile(r"^(?:static\s+)?[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*\([^;{]*\)\s*\{", re.M)
_CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
_VIA_TABLE = re.compile(r"->\s*([A-Za-z_]\w*)\s*\(")
_TABLE_ENTRY = re.compile(r"\.([A-Za-z_]\w*)\s*=\s*([A-Za-z_]\w*)\s*[,}]")


def _index(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _bodies(source: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for m in _DEF.finditer(source):
        depth, i = 1, m.end()
        while depth and i < len(source):
            depth += {"{": 1, "}": -1}.get(source[i], 0)
            i += 1
        out[m.group(1)] = source[m.end():i]
    return out


def reachable_writers(sources: list[str], root: str = "cmd_join_temp") -> set[str]:
    bodies: dict[str, str] = {}
    for src in sources:
        bodies.update(_bodies(src))
    table = {m.group(1): m.group(2) for src in sources for m in _TABLE_ENTRY.finditer(src)}
    seen: set[str] = set()
    todo = [root]
    hit: set[str] = set()
    while todo:
        fn = todo.pop()
        if fn in seen or fn not in bodies:
            continue
        seen.add(fn)
        for callee in _CALL.findall(bodies[fn]):
            if callee in WRITERS:
                hit.add(callee)
            todo.append(callee)
        todo.extend(table[f] for f in _VIA_TABLE.findall(bodies[fn]) if f in table)
    return hit


def test_the_temporary_join_reaches_no_saved_network_writer():
    for unit, paths in UNITS.items():
        sources = [_index(p) for p in paths]
        assert "cmd_join_temp" in _bodies("\n".join(sources)), unit
        assert reachable_writers(sources) == set(), unit


def test_the_plain_join_does_reach_a_writer_so_the_scan_is_not_blind():
    wpa_cli = [_index("apps/system/bin/wpa_cli/wpa_cli.c"), _index("apps/system/bin/wpa_cli/wpa_cli_cli.c")]
    assert reachable_writers(wpa_cli, root="wpa_exec") == set(WRITERS)


def test_a_writer_added_to_the_temporary_path_is_found():
    for unit, paths in UNITS.items():
        sources = [_index(p) for p in paths]
        mutated = [s.replace("cmd_join_temp(", "cmd_join_temp_dropped(") for s in sources]
        mutated.append("static int cmd_join_temp(void) { return known_yaml_save(0, 0, 0, 0, 0); }\n")
        assert reachable_writers(mutated) == {"known_yaml_save"}, unit
        via_helper = list(sources) + [
            "static void helper(void) { known_yaml_store_write(0, 0); }\n"
            "static int cmd_join_temp(void) { helper(); return 0; }\n"]
        via_helper[0] = via_helper[0].replace("cmd_join_temp(", "cmd_join_temp_dropped(")
        via_helper[1] = via_helper[1].replace("cmd_join_temp(", "cmd_join_temp_dropped(")
        assert reachable_writers(via_helper) == {"known_yaml_store_write"}, unit
