"""MEM-01 AC1/AC3: no launch allocation fails silently, and the load keeps no
buffer that grows with the code it loads.

ICONS-02 made the CardPuter launcher fail with ENOMEM and not one log line,
because the allocation that failed (a relocation buffer) was one of the silent
ones. Reads `loader.c` and `supervisor.c` from the git index (LEG-38), strips
comments, and asks that:

- every `return -ENOMEM;` / `return ESP_ERR_NO_MEM;` of the load path and of
  `launch_policy_keeping` has an `alloc failed` log earlier in its own block;
- a failed section-table allocation in `duneos_loader_load` is logged;
- a successful launch logs `launch mem:` when /sys/module/supervisor/parameters/log_launches is on;
- `apply_relocations` allocates nothing from a RELA section's size and has no
  local array above 64 B (LEG-37: it runs on main_task's 3584 B stack).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
LOADER_C = "kernel/duneos_loader/src/loader.c"
SUPERVISOR_C = "kernel/duneos_kernel/src/supervisor.c"

# The first two translate codes between conventions; the third is a stack-depth
# refusal that reports its own numbers, not an allocation that failed.
NOT_ALLOCATIONS = {"rc_to_esp", "esp_to_errno", "captured_stack_guard"}

_TOKENS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
_RETURNS_ENOMEM = re.compile(r"\breturn\s+(?:-ENOMEM|ESP_ERR_NO_MEM)\s*;")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def strip_comments(text):
    def keep(m):
        s = m.group(0)
        return s if s.startswith('"') else "\n" * s.count("\n")
    return _TOKENS.sub(keep, text)


def function_bodies(src):
    """name -> (offset, body) for each top-level function definition."""
    out = {}
    for m in re.finditer(r"^[A-Za-z_][\w \*\n]*?\b(\w+)\([^;{]*\)\s*\{", src, flags=re.M):
        depth, i = 1, m.end()
        while depth and i < len(src):
            depth += {"{": 1, "}": -1}.get(src[i], 0)
            i += 1
        out[m.group(1)] = (m.end(), src[m.end():i - 1])
    return out


def block_before(body, pos):
    """The text of the innermost block containing `pos`, up to `pos`."""
    depth = 0
    for i in range(pos - 1, -1, -1):
        if body[i] == "}":
            depth += 1
        elif body[i] == "{":
            if depth == 0:
                return body[i + 1:pos]
            depth -= 1
    return body[:pos]


def unlogged_enomem(src, only=None):
    bad = []
    for name, (_, body) in function_bodies(src).items():
        if name in NOT_ALLOCATIONS or (only and name not in only):
            continue
        for m in _RETURNS_ENOMEM.finditer(body):
            if "alloc failed" not in block_before(body, m.start()):
                line = body[:m.start()].count("\n") + 1
                bad.append(f"{name}(): {m.group(0)} at body line {line}")
    return bad


def test_loader_returns_no_silent_enomem():
    assert unlogged_enomem(strip_comments(blob(LOADER_C))) == []


def test_launch_policy_keeping_returns_no_silent_enomem():
    src = strip_comments(blob(SUPERVISOR_C))
    assert "launch_policy_keeping" in function_bodies(src)
    assert unlogged_enomem(src, only={"launch_policy_keeping"}) == []


def test_section_table_failure_is_logged():
    src = strip_comments(blob(LOADER_C))
    body = function_bodies(src)["duneos_loader_load"][1]
    m = re.search(r"rc\s*==\s*-ENOMEM", body)
    assert m, "duneos_loader_load no longer tests the image-open ENOMEM"
    assert "alloc failed" in body[m.end():m.end() + 200]


def test_a_launch_logs_its_memory():
    src = strip_comments(blob(SUPERVISOR_C))
    assert re.search(r'klog_launch\(TAG,\s*"launch mem:', src)


def test_manifest_oom_is_refused_not_booted_with_defaults():
    body = function_bodies(strip_comments(blob(LOADER_C)))["extract_manifest"][1]
    m = re.search(r"if\s*\(\s*!root\s*&&\s*s_cjson_oom\s*\)\s*\{(.*?)return\s+ESP_ERR_NO_MEM;",
                  body, re.S)
    assert m, "extract_manifest must tell a cJSON out-of-memory from a parse error"
    assert "alloc failed" in m.group(1)
    assert body.index("s_cjson_oom") < body.index("booting with defaults")


def test_relocations_are_not_buffered_whole():
    body = function_bodies(strip_comments(blob(LOADER_C)))["apply_relocations"][1]
    assert not re.search(r"malloc\s*\(\s*\w+->sh_size", body)
    assert not re.search(r"\brelas\b", body)


def test_apply_relocations_has_no_large_local_array():
    src = strip_comments(blob(LOADER_C))
    body = function_bodies(src)["apply_relocations"][1]
    for m in re.finditer(r"\b[A-Za-z_]\w*\s+\**\w+\s*\[\s*([^\]]+?)\s*\]\s*[;=]", body):
        size = m.group(1)
        assert size.isdigit(), f"array bound `{size}` is not a literal; keep it under 64 B"
        assert int(size) <= 64, f"local array of {size} elements in apply_relocations"


def test_relocation_chunk_is_at_most_one_kib():
    src = strip_comments(blob(LOADER_C))
    entries = int(re.search(r"#define\s+RELA_CHUNK_ENTRIES\s+(\d+)u", src).group(1))
    assert entries * 12 <= 1024


def test_iconcache_summary_reports_unreadable_and_exits_on_it():
    src = strip_comments(blob("apps/system/iconcache/iconcache.c"))
    assert re.search(r'DLOG[IW]\("theme[^;]*unreadable', src)
    assert "duneos_exit(ic_exit_code(" in src


def test_the_checker_catches_a_silent_return():
    silent = "static int f(void)\n{\n    if (!p) return -ENOMEM;\n    return 0;\n}\n"
    logged = ('static int f(void)\n{\n    if (!p) {\n        klog_e(TAG, "alloc failed: x");\n'
              "        return -ENOMEM;\n    }\n    return 0;\n}\n")
    assert unlogged_enomem(silent)
    assert unlogged_enomem(logged) == []
