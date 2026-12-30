"""RAM-02: the CardPuter gets its WiFi RAM without shrinking the app arena.

Three things buy it, and each is pinned here from the git index (LEG-38):

- `launch_autoboot()` no longer owns 12928 B of permanent .bss;
- the heap runs from flash (CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH), which is safe
  only while no ISR registered with ESP_INTR_FLAG_IRAM, and no IRAM_ATTR function,
  reaches the heap — the audit of specs/SPEC-ram-02-cardputer-wifi-ram.md;
- wpa_supplicant publishes its state files with every failure logged, because with
  WiFi up tmpfs refuses a new chunk and `iw scan` timed out in silence.
"""

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import sdkconfig_check  # noqa: E402

MAIN_C = "kernel/duneos_boot/duneos_boot.c"
WIFI_DAEMON_C = "apps/system/wpa_supplicant/wpa_supplicant.c"
VFS_TMP_C = "kernel/duneos_kernel/src/vfs_tmp.c"
OPTION = "HEAP_PLACE_FUNCTION_INTO_FLASH"
BOARDS = ("m5stack-cardputer", "lilygo-t-embed-cc1101")

_TOKENS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)
_ALLOC = re.compile(r"\b(?:calloc|malloc|osal_mem_\w+)\s*\(")
_HEAP_CALL = re.compile(
    r"\b(?:malloc|calloc|realloc|free|heap_caps_\w+|multi_heap_\w+|osal_mem_\w+)\s*\(")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def tracked(*dirs, suffix=".c"):
    return [p for p in git("ls-files", "--", *dirs).splitlines() if p.endswith(suffix)]


def strip_comments(text):
    def keep(m):
        s = m.group(0)
        return s if s.startswith('"') else "\n" * s.count("\n")
    return _TOKENS.sub(keep, text)


def matching_brace(src, open_at):
    depth = 0
    for i in range(open_at, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return len(src)


def function_bodies(src):
    out = {}
    for m in re.finditer(r"^[A-Za-z_][\w \*\n]*?\b(\w+)\([^;{]*\)\s*\{", src, flags=re.M):
        out[m.group(1)] = src[m.end():matching_brace(src, m.end() - 1)]
    return out


def open_text(body, pos):
    """The text before `pos` that is still in scope: closed blocks are dropped,
    so a free inside an earlier `if { ... }` does not count for a later return."""
    kept, marks = [], []
    for ch in body[:pos]:
        if ch == "{":
            marks.append(len(kept))
        elif ch == "}" and marks:
            del kept[marks.pop():]
            continue
        kept.append(ch)
    return "".join(kept)


def innermost_block(body, pos):
    depth = 0
    for i in range(pos - 1, -1, -1):
        if body[i] == "}":
            depth += 1
        elif body[i] == "{":
            if depth == 0:
                return body[i + 1:pos]
            depth -= 1
    return ""


def unfreed_returns(body):
    """Returns after the allocation that leak it. The allocation-failure block
    (the one logging `alloc failed`) holds nothing yet and is exempt."""
    alloc = _ALLOC.search(body)
    if not alloc:
        return ["no allocation"]
    var = re.search(r"(\w+)\s*=\s*$", body[:alloc.start()].rstrip().rstrip("(") + " ")
    name = var.group(1) if var else r"\w+"
    freed = re.compile(r"\b(?:free|osal_mem_free)\s*\(\s*(?:\w+\s*,\s*)?" + name + r"\s*\)")
    bad = []
    for m in re.finditer(r"\breturn\b", body[alloc.end():]):
        pos = alloc.end() + m.start()
        if "alloc failed" in innermost_block(body, pos):
            continue
        if not freed.search(open_text(body, pos)):
            bad.append(f"return at body line {body[:pos].count(chr(10)) + 1}")
    return bad


def test_main_holds_no_static_app_list():
    src = strip_comments(blob(MAIN_C))
    assert not re.search(r"\bstatic\s+duneos_app_info_t\b", src)


def test_launch_autoboot_allocates_logs_and_frees():
    body = function_bodies(strip_comments(blob(MAIN_C)))["launch_autoboot"]
    assert _ALLOC.search(body), "the autoboot list must come from the heap"
    assert "alloc failed" in body
    assert unfreed_returns(body) == []


def test_the_autoboot_checker_catches_a_leak():
    leaky = ("static int f(void)\n{\n    int *a = malloc(8);\n"
             '    if (!a) {\n        klog_e(TAG, "alloc failed");\n        return 0;\n    }\n'
             "    if (x) {\n        free(a);\n        return 0;\n    }\n"
             "    return 1;\n}\n")
    tidy = leaky.replace("    return 1;", "    free(a);\n    return 1;")
    assert unfreed_returns(function_bodies(leaky)["f"])
    assert unfreed_returns(function_bodies(tidy)["f"]) == []


def test_defaults_place_the_heap_in_flash():
    text = (REPO_ROOT / "sdkconfig.defaults").read_text(encoding="utf-8")
    assert f"CONFIG_{OPTION}=y" in text.splitlines()
    committed = sdkconfig_check.parse_sdkconfig(blob("sdkconfig.defaults"))
    assert committed.get(f"CONFIG_{OPTION}") == "y"


def test_no_board_yaml_overrides_the_heap_placement():
    for path in tracked("boards", suffix="board.yaml"):
        assert OPTION not in blob(path), path


@pytest.mark.parametrize("board", BOARDS)
def test_generated_board_config_keeps_the_heap_in_flash(board, regenerated_root):
    declared = sdkconfig_check.declared_config([
        regenerated_root / "sdkconfig.defaults",
        regenerated_root / "boards" / board / "sdkconfig.board",
    ])
    assert declared.get(f"CONFIG_{OPTION}") == "y"


def iram_heap_violations(src):
    src = strip_comments(src)
    bad = []
    for m in re.finditer(r"\bIRAM_ATTR\b", src):
        paren = src.find("(", m.end())
        brace = src.find("{", m.end())
        semi = src.find(";", m.end())
        if paren < 0 or brace < 0 or (0 <= semi < brace):
            continue
        name = re.search(r"(\w+)\s*$", src[m.end():paren])
        body = src[brace:matching_brace(src, brace)]
        call = _HEAP_CALL.search(body)
        if call:
            bad.append(f"{name.group(1) if name else '?'}() calls {call.group(0)}")
    return bad


def test_no_iram_function_touches_the_heap():
    found = []
    for path in tracked("kernel", "arch", "platform", "lib"):
        found += [f"{path}: {v}" for v in iram_heap_violations(blob(path))]
    assert found == []


# The scheduler's two interrupts are in internal RAM, and the build proves on the linked image that nothing they reach
# is in flash, where the heap's code is (dbt.iramcheck).
SCHED_PORT = "platform/esp_idf/sched/"
# None of these handlers takes or gives memory: test_no_iram_function_touches_the_heap covers each file.
IRAM_FLAG_ALLOWED = {
    "arch/xtensa_esp32s3/hal/ll_intr.c",         # the owner of the interrupt lines: it reads the flag
    "arch/xtensa_esp32s3/hal/hal_chip_probe.c",  # never shipped: it measures the handlers of both kinds
    "arch/xtensa_esp32s3/hal/ll_rtc_intr.c",     # the brown-out detector, which has to bite during a flash write
    "arch/riscv32/hal/hal_dsi_display.c",        # the next frame of the ESP32-P4's panel, due every 16 ms
}


def test_no_source_registers_an_iram_interrupt():
    offenders = [p for p in tracked("kernel", "arch", "platform", "lib")
                 if not p.startswith(SCHED_PORT) and p not in IRAM_FLAG_ALLOWED and "ESP_INTR_FLAG_IRAM" in strip_comments(blob(p))]
    assert offenders == []


def test_the_iram_checker_catches_a_planted_violation():
    planted = ("static bool IRAM_ATTR cb(void *u)\n{\n    char *p = malloc(4);\n"
               "    return p != NULL;\n}\n")
    clean = ("static bool IRAM_ATTR cb(void *u)\n{\n    return u != NULL;\n}\n"
             "static void other(void)\n{\n    free(NULL);\n}\n")
    assert iram_heap_violations(planted) == ["cb() calls malloc("]
    assert iram_heap_violations(clean) == []
    assert iram_heap_violations("void IRAM_ATTR f(void);\nvoid g(void) { free(0); }\n") == []


def test_o_trunc_keeps_the_first_chunk():
    src = strip_comments(blob(VFS_TMP_C))
    m = re.search(r"if\s*\(\s*flags\s*&\s*O_TRUNC\s*\)\s*\{(.*?)\}", src, re.S)
    assert m and "tmpfs_file_reset(" in m.group(1)


# ---- wpa_supplicant -----------------------------------------------------------

def daemon_src():
    return strip_comments(blob(WIFI_DAEMON_C))


def unconsumed_writes(src):
    """`write(` calls whose result feeds nothing, `(void)` casts and `if (x) write()` included."""
    bad = []
    for m in re.finditer(r"(?<![\w.>])write\s*\(", src):
        before = src[:m.start()].rstrip()
        if before and (before[-1] in "=(,!<>&|?:+-" or re.search(r"\breturn$", before)):
            continue
        bad.append(m.group(0))
    return bad


def test_daemon_checks_every_write():
    assert unconsumed_writes(daemon_src()) == []


def test_the_write_checker_catches_planted_bare_calls():
    for planted in ("void f(void) {\n    write(fd, b, n);\n}\n",
                    "void f(void) {\n    if (x) write(fd, b, n);\n}\n",
                    "void f(void) {\n    (void)write(fd, b, n);\n}\n",
                    "void f(void) {\n    a = 1; write(fd, b, n);\n}\n"):
        assert unconsumed_writes(planted), planted
    for clean in ("void f(void) {\n    ssize_t w = write(fd, b, n);\n}\n",
                  "void f(void) {\n    if (write(fd, b, n) < 0) {}\n}\n",
                  "ssize_t f(void) {\n    return write(fd, b, n);\n}\n"):
        assert unconsumed_writes(clean) == [], clean


def block_after(src, start):
    """The `{...}` of the first `if (...) {` at or after `start`, or None. A condition may hold
    one level of parentheses, a cast included: `if (w != (ssize_t)len) {` is the block."""
    m = re.compile(r"\bif\s*\((?:[^()]|\([^()]*\))*\)\s*\{").search(src, start)
    if not m:
        return None
    return src[m.end():matching_brace(src, m.end() - 1)]


def test_daemon_logs_every_published_file_failure():
    src = daemon_src()
    opens = list(re.finditer(r"\bfd\s*=\s*open\s*\([^;]*O_WRONLY[^;]*;", src))
    writes = list(re.finditer(r"\bw\s*=\s*write\s*\([^;]*;", src))
    assert opens and writes
    for m in opens + writes:
        block = block_after(src, m.end())
        assert block is not None and "DLOGW" in block, m.group(0)
    assert len(opens) == 1, "published files must all go through publish_file"


def app_main_parts(src):
    body = function_bodies(src)["app_main"]
    return body, body.index("for (;;)")


def test_daemon_seeds_the_scan_sequence_before_the_loop():
    src = daemon_src()
    body, loop = app_main_parts(src)
    init = body.index("publish_initial_state(")
    assert init < loop
    initial = function_bodies(src)["publish_initial_state"]
    m = re.search(r"\b(seed_reply_seq)\s*\(", initial)
    assert m and initial.index("seed_reply_seq(") < initial.index("publish_file(")
    assert "O_RDONLY" in function_bodies(src)[m.group(1)]
    assert "WPA_REPLY_PATH" in function_bodies(src)[m.group(1)]


def test_daemon_writes_each_published_file_before_any_wifi_call():
    src = daemon_src()
    body, loop = app_main_parts(src)
    init = body.index("publish_initial_state(")
    assert init < loop
    wifi_calls = [m.start() for m in re.finditer(r"\bduneos_wifi_\w+\s*\(", body)]
    assert all(pos > init for pos in wifi_calls)
    initial = function_bodies(src)["publish_initial_state"]
    assert "duneos_wifi_" not in initial
    for path in ("AMBIENT_NET_STATUS_PATH", "WPA_REPLY_PATH", "WPA_REQ_PATH"):
        assert re.search(r"publish_file\s*\(\s*" + path + r"\b", initial), path
    assert "publish_ambient(" in body[:init]
    assert body.index("publish_ambient(") < init
