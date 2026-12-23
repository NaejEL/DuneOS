"""A temporary join never reaches the saved-networks writers.

`iw dev wlan0 connect` and the daemon's `JOINTEMP` are session-only: from `cmd_join_temp` in each of
`wpa_supplicant` and `iw`, no call chain through the unit's own functions reaches `known_yaml_save`
or `known_yaml_store_write`. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

WRITERS = ("wpa_conf_save", "known_yaml_save", "known_yaml_store_write")

# unit -> (sources, root of the session-only join)
UNITS = {
    "wpa_supplicant": (("apps/system/wpa_supplicant/wpa_supplicant.c",
                        "apps/system/wpa_supplicant/wpa_ctrl.c",
                        "apps/system/wpa_supplicant/wifi_policy.c"), "op_select"),
    "iw": (("apps/system/bin/iw/iw.c", "apps/system/bin/iw/iw_cli.c"), "cmd_join_temp"),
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


def reachable_writers(sources: list[str], root: str) -> set[str]:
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
    for unit, (paths, root) in UNITS.items():
        sources = [_index(p) for p in paths]
        assert root in _bodies("\n".join(sources)), unit
        assert reachable_writers(sources, root) == set(), unit


def test_only_the_save_config_verb_calls_the_daemon_save_operation():
    src = _index("apps/system/wpa_supplicant/wpa_ctrl.c")
    assert src.count("ops->save(") == 1
    branch = src[src.index("case V_SAVE:"):src.index("case V_DISCONNECT:")]
    assert "ops->save(" in branch


def test_the_save_config_path_does_reach_the_writer_so_the_scan_is_not_blind():
    src = _index("apps/system/wpa_supplicant/wpa_supplicant.c")
    body = src[src.index("static int op_save"):].split("\n}\n")[0]
    assert '"wpa_migrate"' in body and '"-w"' in body
    main = _index("apps/system/wpa_migrate/wpa_migrate_main.c")
    assert "wpa_save_snapshot(" in main and "wpa_conf_save" in main


def test_a_writer_added_to_the_temporary_path_is_found():
    for unit, (paths, root) in UNITS.items():
        sources = [_index(p) for p in paths]
        mutated = [s.replace(root + "(", root + "_dropped(") for s in sources]
        mutated.append("static int %s(void) { return known_yaml_save(0, 0, 0, 0, 0); }\n" % root)
        assert reachable_writers(mutated, root) == {"known_yaml_save"}, unit
        via_helper = [s.replace(root + "(", root + "_dropped(") for s in sources]
        via_helper.append("static void helper(void) { known_yaml_store_write(0, 0); }\n"
                          "static int %s(void) { helper(); return 0; }\n" % root)
        assert reachable_writers(via_helper, root) == {"known_yaml_store_write"}, unit
