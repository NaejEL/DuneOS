"""NET-CORE-01 AC13 - the app headers carry the kernel's interface layouts.

`tests/host/test_netdev_layout.c` compares, at compile time, every size and offset of the
app-facing `struct ifreq`, `struct ifaddrs` and `struct rtentry` (sdk/net/include/posix) with
the kernel's copies in `<duneos/net.h>`. This test builds it from the git index in `tmp_path`
(LEG-38) and proves the check has teeth: a perturbed app header must fail the compile.
"""

import shutil
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

APP_HEADERS = ("sdk/net/include/posix/net/if.h",
               "sdk/net/include/posix/ifaddrs.h",
               "sdk/net/include/posix/net/route.h")
KERNEL_HEADERS = ("kernel/duneos_kernel/include/duneos/net.h",
                  "kernel/duneos_kernel/include/duneos/socket.h",
                  "kernel/duneos_kernel/include/duneos/poll.h")
CHECK = "tests/host/test_netdev_layout.c"


def git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def stage(tmp_path, mutate=None):
    for path in APP_HEADERS + KERNEL_HEADERS + (CHECK,):
        text = git_show(path)
        if mutate and path == mutate[0]:
            assert mutate[1] in text, f"{mutate[1]!r} not in {path}"
            text = text.replace(mutate[1], mutate[2], 1)
        dest = tmp_path / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(text)
    return tmp_path


def compile_check(root):
    gcc = shutil.which("gcc")
    assert gcc, "gcc is needed: the host C suite is built with it"
    return subprocess.run(
        [gcc, "-std=c17", "-D_POSIX_C_SOURCE=200809L", "-fsyntax-only",
         f"-I{root / 'sdk/net/include/posix'}", f"-I{root / 'kernel/duneos_kernel/include'}",
         str(root / CHECK)],
        capture_output=True, text=True)


def test_the_app_headers_match_the_kernel_layouts(tmp_path):
    done = compile_check(stage(tmp_path))
    assert done.returncode == 0, done.stderr


def test_a_wider_interface_name_in_the_app_header_is_caught(tmp_path):
    root = stage(tmp_path, ("sdk/net/include/posix/net/if.h",
                            "char ifr_name[IF_NAMESIZE];", "char ifr_name[IF_NAMESIZE + 4];"))
    done = compile_check(root)
    assert done.returncode != 0
    assert "ifr" in done.stderr


def test_a_changed_flags_type_in_the_ifaddrs_header_is_caught(tmp_path):
    root = stage(tmp_path, ("sdk/net/include/posix/ifaddrs.h",
                            "unsigned int     ifa_flags;", "unsigned long long ifa_flags;"))
    assert compile_check(root).returncode != 0


def test_a_changed_rtentry_field_is_caught(tmp_path):
    root = stage(tmp_path, ("sdk/net/include/posix/net/route.h",
                            "unsigned short  rt_flags;", "unsigned int    rt_flags;"))
    assert compile_check(root).returncode != 0
