"""OSAL-03 - the app libc and the kernel libc agree on what crosses the API.

The record `tools/dbt/libc_layout.json` is measured by `dbt libc-layout
--probe` wherever the toolchain and ESP-IDF exist; this test reads it, and the
submodule pin, from the git index, so CI gates it without either (LEG-38).
"""

import copy
import json
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import libclayout  # noqa: E402

REQUIRED_TYPES = ("time_t", "off_t", "ssize_t", "clockid_t", "mode_t",
                  "struct stat", "struct timespec", "struct timeval",
                  "struct tm", "struct dirent", "pthread_t", "pthread_mutex_t",
                  "pthread_attr_t", "pthread_cond_t", "pthread_condattr_t",
                  "pthread_rwlock_t", "pthread_rwlockattr_t", "pthread_once_t",
                  "pthread_key_t", "sem_t",
                  "sigset_t", "sig_atomic_t", "pid_t", "struct sigaction", "fd_set")
REQUIRED_VALUES = ("O_RDONLY", "O_CREAT", "O_NONBLOCK", "F_GETFL", "FD_CLOEXEC",
                   "ENOENT", "EACCES", "ERANGE", "EAGAIN", "TIMER_ABSTIME",
                   "SIGINT", "SIGTERM", "SIGKILL", "SIGABRT", "SIG_DFL", "SIG_IGN",
                   "SA_RESETHAND", "E2BIG", "FD_SETSIZE")
# The attribute fields libdune writes and the kernel reads (POSIX-03).
REQUIRED_OFFSETS = ("pthread_attr_t_stacksize", "pthread_attr_t_detachstate",
                    "pthread_mutexattr_t_type", "pthread_condattr_t_clock",
                    "struct_sigaction_sa_handler", "struct_sigaction_sa_flags")


def git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def record():
    return json.loads(git_show(libclayout.RECORD))


def ident(label):
    return label.replace(" ", "_")


def test_app_and_kernel_layouts_agree():
    rec = record()
    assert libclayout.differences(rec["app"], rec["kernel"]) == []


def test_the_record_covers_the_spec_types_and_values():
    app = record()["app"]
    for t in REQUIRED_TYPES:
        assert ident(t) in app["sizes"], t
        assert ident(t) in app["aligns"], t
    for v in REQUIRED_VALUES:
        assert v in app["values"], v
    assert "struct_stat_st_size" in app["offsets"]
    for o in REQUIRED_OFFSETS:
        assert o in app["offsets"], o


def test_a_perturbed_value_is_reported():
    rec = record()
    bent = copy.deepcopy(rec)
    bent["app"]["values"]["O_CREAT"] += 1
    bent["app"]["sizes"]["time_t"] += 4
    bent["kernel"]["offsets"].pop("struct_stat_st_size")
    bent["app"]["sizes"]["pthread_cond_t"] += 4
    bent["app"]["sizes"]["sem_t"] += 4
    bent["app"]["values"]["TIMER_ABSTIME"] += 1
    bent["kernel"]["offsets"]["pthread_condattr_t_clock"] += 4
    bent["app"]["values"]["SIGTERM"] += 1
    bent["app"]["values"]["SA_RESETHAND"] += 1
    bent["kernel"]["sizes"]["sigset_t"] += 4
    bent["app"]["sizes"]["fd_set"] += 4
    bent["kernel"]["values"]["FD_SETSIZE"] += 8
    found = libclayout.differences(bent["app"], bent["kernel"])
    assert any(line.startswith("values.O_CREAT") for line in found)
    assert any(line.startswith("sizes.time_t") for line in found)
    assert any(line.startswith("offsets.struct_stat_st_size") for line in found)
    for line in ("sizes.pthread_cond_t", "sizes.sem_t", "values.TIMER_ABSTIME",
                 "offsets.pthread_condattr_t_clock", "values.SIGTERM",
                 "values.SA_RESETHAND", "sizes.sigset_t", "sizes.fd_set",
                 "values.FD_SETSIZE"):
        assert any(f.startswith(line) for f in found), line


def test_api_types_are_read_from_the_api_header():
    types = libclayout.api_types(git_show(libclayout.API_HEADER))
    for t in ("pthread_t", "pthread_mutex_t", "clockid_t", "ssize_t",
              "struct stat", "struct timespec", "struct timeval"):
        assert t in types
    assert not any(t.startswith("duneos_") for t in types)


def test_api_types_skip_what_the_header_defines_itself():
    text = "typedef struct { int a; } own_t;\nstruct own_s { int b; };\n" \
           "int f(own_t *a, struct own_s *b, mode_t m, struct stat *s);\n"
    types = libclayout.api_types(text)
    assert "mode_t" in types and "struct stat" in types
    assert "own_t" not in types and "struct own_s" not in types


def test_probe_assembly_is_parsed_into_groups():
    asm = ("probe_size_time_t:\n\t.word\t8\nprobe_align_time_t:\n\t.word\t8\n"
           "probe_off_struct_stat_st_size:\n\t.word\t44\n"
           "probe_val_O_CREAT:\n\t.word\t512\n"
           "probe_val_O_RDONLY:\n\t.zero\t4\n")
    groups = libclayout.group_probe(libclayout.parse_probe_asm(asm))
    assert groups["sizes"] == {"time_t": 8}
    assert groups["aligns"] == {"time_t": 8}
    assert groups["offsets"] == {"struct_stat_st_size": 44}
    assert groups["values"] == {"O_CREAT": 512, "O_RDONLY": 0}


def test_aggregate_initialisers_are_not_probed_as_values():
    dm = ("#define O_CREAT 0x200\n#define PTHREAD_ONCE_INIT {0}\n"
          "#define PTHREAD_MUTEX_INITIALIZER ((x)0)\n#define PTHREAD_MUTEX_NORMAL 0\n")
    assert sorted(libclayout.defined_macros(dm)) == ["O_CREAT",
                                                     "PTHREAD_MUTEX_NORMAL"]
