"""OSAL-03: the app libc and the kernel libc agree on what crosses `duneos_api_t`.

Apps compile against the vendored PicoLibc headers, the kernel against ESP-IDF's
(the toolchain's PicoLibc plus `esp_libc/platform_include`). The two never link,
so the only contract between them is the layout of the types the API table
passes, plus the flag and errno values an app hands the kernel. This module
measures both header sets with the same compiler and records the result in a
tracked JSON file; a pytest compares the record with itself and with the
submodule pin, so CI, which has no toolchain, still gates it.
"""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from . import applibc
from .constants import DUNEOS_ROOT, SDK_INCLUDE

RECORD = "tools/dbt/libc_layout.json"
API_HEADER = "kernel/duneos_kernel/include/duneos/api.h"

SYSTEM_HEADERS = (
    "dirent.h", "errno.h", "fcntl.h", "poll.h", "pthread.h", "semaphore.h",
    "signal.h", "stdint.h", "stdbool.h", "stddef.h", "sys/stat.h",
    "sys/select.h", "sys/time.h", "sys/types.h", "termios.h", "time.h", "unistd.h",
)

# The POSIX fields of the structs an app reads or fills: the layout gate
# records where each one sits, not only how big the struct is.
STRUCT_FIELDS = {
    "struct stat": ("st_dev", "st_ino", "st_mode", "st_nlink", "st_uid",
                    "st_gid", "st_size", "st_atime", "st_mtime", "st_ctime"),
    "struct timespec": ("tv_sec", "tv_nsec"),
    "struct timeval": ("tv_sec", "tv_usec"),
    # What the app libc's calendar functions fill and libdune's callers read (POSIX-03).
    "struct tm": ("tm_sec", "tm_min", "tm_hour", "tm_mday", "tm_mon", "tm_year",
                  "tm_wday", "tm_yday", "tm_isdst"),
    "struct dirent": ("d_ino", "d_type", "d_name"),
    # The fields libdune writes and the kernel reads back (POSIX-03).
    "pthread_attr_t": ("is_initialized", "stacksize", "schedparam", "detachstate"),
    "pthread_mutexattr_t": ("is_initialized", "type"),
    "pthread_condattr_t": ("is_initialized", "clock"),
    "pthread_rwlockattr_t": ("is_initialized",),
    # What libdune's sigaction() reads and fills (POSIX-04).
    "struct sigaction": ("sa_handler", "sa_mask", "sa_flags"),
}
# Types and values named whether or not api.h spells them: the spec's list.
ALWAYS_TYPES = ("time_t", "off_t", "ssize_t", "clockid_t", "mode_t",
                "struct stat", "struct timespec", "struct timeval", "fd_set",
                "struct tm", "struct dirent", "pthread_cond_t", "pthread_condattr_t",
                "pthread_rwlock_t", "pthread_rwlockattr_t", "pthread_once_t",
                "pthread_key_t", "sem_t",
                # The signal types a kernel-facing signature names (POSIX-04):
                # kill() takes a pid_t, sigaction() a sigset_t and a struct.
                "sigset_t", "sig_atomic_t", "pid_t", "struct sigaction")

# Object-like macros whose value an app hands to the kernel or reads back.
VALUE_MACROS = re.compile(
    r"^(?:O_[A-Z_]+|F_[A-Z_]+|FD_CLOEXEC|FD_SETSIZE|E[A-Z0-9]+|S_I[A-Z]+|SEEK_(?:SET|CUR|END)"
    r"|SIG[A-Z0-9_]*|SA_[A-Z]+|_NSIG"
    r"|CLOCK_[A-Z_]+|TIMER_ABSTIME|POLL[A-Z]+|DT_[A-Z]+|PTHREAD_[A-Z_]+|TCSA[A-Z]+|NAME_MAX"
    r"|PATH_MAX)$")

AGGREGATE_MACRO = re.compile(r"(?:INITIALIZER|_INIT)$")

_TYPE_NAME = re.compile(r"\b([A-Za-z_]\w*_t)\b")
_STRUCT_NAME = re.compile(r"\bstruct\s+([A-Za-z_]\w*)\b")
_OWN_TYPEDEF = re.compile(r"\}\s*([A-Za-z_]\w*)\s*;|typedef\s[^;{]*?\b(\w+)\s*;")
_OWN_STRUCT = re.compile(r"\bstruct\s+(\w+)\s*\{")
_DEFINE = re.compile(r"^#define\s+(\w+)\s+(.+)$")
_PROBE_WORD = re.compile(r"^(probe_\w+):\s*$")
_WORD_VALUE = re.compile(r"^\s*\.(?:word|long|4byte|int)\s+(-?\w+)")
_ZERO_VALUE = re.compile(r"^\s*\.zero\s+\d+")

LAYOUT_KEYS = ("sizes", "aligns", "offsets", "values")


def api_types(api_text: str) -> list:
    """The libc types `duneos_api_t` mentions, read from the header: every
    `*_t` and `struct` name it uses that it does not define itself."""
    body = re.sub(r"/\*.*?\*/", " ", api_text, flags=re.S)
    own = {m.group(1) or m.group(2) for m in _OWN_TYPEDEF.finditer(body)}
    own |= {m.group(1) for m in _OWN_STRUCT.finditer(body)}
    found = {t for t in _TYPE_NAME.findall(body)
             if t not in own and not t.startswith("duneos_")}
    found |= {f"struct {s}" for s in _STRUCT_NAME.findall(body)
              if s not in own and not s.startswith("duneos_")}
    return sorted(found | set(ALWAYS_TYPES))


def _ident(label: str) -> str:
    return re.sub(r"\W", "_", label)


def probe_source(types: list, macros: list) -> str:
    lines = [f"#if __has_include(<{h}>)\n#include <{h}>\n#endif"
             for h in SYSTEM_HEADERS]
    lines.append("#if !__has_include(<semaphore.h>)\ntypedef void *sem_t;\n#endif")
    for t in types:
        i = _ident(t)
        lines.append(f"const unsigned probe_size_{i} = sizeof({t});")
        lines.append(f"const unsigned probe_align_{i} = _Alignof({t});")
    for t, fields in STRUCT_FIELDS.items():
        for f in fields:
            lines.append(f"const unsigned probe_off_{_ident(t)}_{f} = "
                         f"__builtin_offsetof({t}, {f});")
    for m in macros:
        lines.append(f"const long probe_val_{m} = (long)({m});")
    return "\n".join(lines) + "\n"


def parse_probe_asm(asm: str) -> dict:
    """Assembly of `probe_source` -> {symbol: value}."""
    out, name = {}, None
    for line in asm.splitlines():
        m = _PROBE_WORD.match(line)
        if m:
            name = m.group(1)
            continue
        v = _WORD_VALUE.match(line)
        if v and name and name not in out:
            out[name] = int(v.group(1), 0)
            name = None
        elif name and _ZERO_VALUE.match(line) and name not in out:
            out[name] = 0
            name = None
    return out


def group_probe(values: dict) -> dict:
    """{symbol: value} -> the record's four groups."""
    groups = {k: {} for k in LAYOUT_KEYS}
    for sym, v in values.items():
        for prefix, key in (("probe_size_", "sizes"), ("probe_align_", "aligns"),
                            ("probe_off_", "offsets"), ("probe_val_", "values")):
            if sym.startswith(prefix):
                groups[key][sym[len(prefix):]] = v
    return groups


def differences(app: dict, kernel: dict) -> list:
    """Every layout fact the two header sets disagree on."""
    bad = []
    for key in LAYOUT_KEYS:
        a, k = app.get(key, {}), kernel.get(key, {})
        for name in sorted(set(a) | set(k)):
            if a.get(name) != k.get(name):
                bad.append(f"{key}.{name}: app={a.get(name)} "
                           f"kernel={k.get(name)}")
    return bad


def defined_macros(dm_text: str) -> dict:
    out = {}
    for line in dm_text.splitlines():
        m = _DEFINE.match(line)
        if (m and VALUE_MACROS.match(m.group(1))
                and not AGGREGATE_MACRO.search(m.group(1))):
            out[m.group(1)] = m.group(2)
    return out


def idf_platform_include() -> Path:
    from .toolchain import esp_idf
    root = esp_idf.find_toolchain_root()
    if root is None:
        raise RuntimeError("ESP-IDF not found: the kernel-side headers need it")
    return root / "components" / "esp_libc" / "platform_include"


# The Kconfig values `esp_libc/platform_include` reads, as the kernel's build
# sdkconfigs carry them (ESP-IDF's PicoLibc, newlib compatibility, VFS I/O).
KERNEL_SDKCONFIG = (
    "#define CONFIG_LIBC_PICOLIBC 1\n"
    "#define CONFIG_LIBC_PICOLIBC_NEWLIB_COMPATIBILITY 1\n"
    "#define CONFIG_VFS_SUPPORT_IO 1\n"
    "#define CONFIG_VFS_SUPPORT_TERMIOS 1\n"
)


def kernel_flags(tc: dict, machine: list, stub: Path) -> list:
    sdk = Path(str(tc["cc"])).parent.parent / "picolibc" / "include"
    stub.mkdir(exist_ok=True)
    (stub / "sdkconfig.h").write_text(KERNEL_SDKCONFIG)
    return machine + [f"-I{stub}", f"-I{SDK_INCLUDE}", "-isystem", str(idf_platform_include()),
                      "-isystem", str(sdk)]


def app_flags(tc: dict, cflags: list) -> list:
    return applibc.machine_flags(cflags) + applibc.include_flags(tc, cflags)


COMMON_FLAGS = ["-std=gnu17", "-D_GNU_SOURCE", "-ffreestanding", "-Os"]


def _run(cc, flags: list, src: Path, out: Path, mode: str):
    done = subprocess.run([str(cc)] + COMMON_FLAGS + flags + [mode, str(src),
                                                              "-o", str(out)],
                          capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(f"layout probe failed to compile:\n{done.stderr}")


def measure(cc, flags: list, types: list, macros: list, work: Path) -> dict:
    src, asm = work / "probe.c", work / "probe.s"
    src.write_text(probe_source(types, macros))
    _run(cc, flags, src, asm, "-S")
    return group_probe(parse_probe_asm(asm.read_text()))


def macro_names(cc, flags: list, work: Path) -> list:
    src, out = work / "macros.c", work / "macros.txt"
    src.write_text("".join(f"#if __has_include(<{h}>)\n#include <{h}>\n#endif\n"
                           for h in SYSTEM_HEADERS))
    done = subprocess.run([str(cc)] + COMMON_FLAGS + flags
                          + ["-dM", "-E", str(src)], capture_output=True,
                          text=True)
    if done.returncode != 0:
        raise RuntimeError(f"macro probe failed:\n{done.stderr}")
    return sorted(defined_macros(done.stdout))


def run_probe(tc: dict, cflags: list) -> dict:
    cc = tc["cc"]
    types = api_types((DUNEOS_ROOT / API_HEADER).read_text())
    machine = applibc.machine_flags(cflags)
    sides = {"app": app_flags(tc, cflags) + [f"-I{SDK_INCLUDE}"],
             "kernel": None}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        sides["kernel"] = kernel_flags(tc, machine, work / "kernel")
        names = sorted(set(macro_names(cc, sides["app"], work))
                       & set(macro_names(cc, sides["kernel"], work)))
        record = {side: measure(cc, flags, types, names, work)
                  for side, flags in sides.items()}
    record["picolibc"] = applibc.pinned_version()
    record["commit"] = pinned_commit()
    record["toolchain"] = applibc._compiler_id(Path(str(cc)))
    record["target"] = machine
    return record


def pinned_commit() -> str:
    out = subprocess.run(["git", "-C", str(DUNEOS_ROOT), "ls-files", "-s",
                          "third_party/picolibc"], capture_output=True,
                         text=True, check=True).stdout.split()
    return out[1] if len(out) > 1 else ""


def record_text(record: dict) -> str:
    return json.dumps(record, indent=1, sort_keys=True) + "\n"


def cmd_libc_layout(args) -> None:
    from .toolchain import get_board_plugin
    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)
    cflags = plugin.cflags(board_cfg, tc)
    record = run_probe(tc, cflags)
    bad = differences(record["app"], record["kernel"])
    if args.probe:
        (DUNEOS_ROOT / RECORD).write_text(record_text(record))
        print(f"  wrote {RECORD}")
    for line in bad:
        print(f"  MISMATCH {line}", file=sys.stderr)
    if bad:
        sys.exit(1)
    print(f"  app and kernel libc agree on {sum(len(record['app'][k]) for k in LAYOUT_KEYS)} facts")
