"""One search order for apps: every hard-coded list of app directories follows the shell's default PATH.

The shell finds a command word in `$PATH`, `/bin:/sd/bin:/sd/apps` by default. The loader's scan, the
launcher, the file browser, `posix_spawnp` and the programs that look for their own image each carry a
list of the same directories; a list in another order can start an older copy on the card where the
shell starts the image's. A list that is a prefix of the default passes (a daemon launcher that looks
only in `/bin` and `/sd/bin`). Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SHELL_SOURCE = "apps/system/shell_core/shell_cmds.c"
SCANNED = ("kernel/", "apps/", "sdk/", "lib/", "platform/", "libdune/")
KNOWN = ("/bin", "/sd/bin", "/sd/apps")

_KNOWN_ALT = "|".join(re.escape(d) for d in KNOWN)
_LITERAL_LIST = re.compile(
    r'"(?:%s)/?"(?:\s*,\s*"(?:%s)/?")+' % (_KNOWN_ALT, _KNOWN_ALT))
_COLON_LIST = re.compile(r'"((?:%s)(?::(?:%s))+)"' % (_KNOWN_ALT, _KNOWN_ALT))
_COMMENTS = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def default_path(source: str) -> list[str]:
    """The directories of `#define DEFAULT_PATH`, its macros resolved."""
    defines = dict(re.findall(r'^#define\s+(\w+)\s+"([^"]*)"\s*$', source, re.M))
    expr = re.search(r"^#define\s+DEFAULT_PATH\s+(.+)$", source, re.M).group(1)
    text = ""
    for literal, macro in re.findall(r'"([^"]*)"|(\w+)', expr):
        text += literal if not macro else defines[macro]
    return text.split(":")


def lists_in(text: str) -> list[list[str]]:
    """Every run of app directories written as consecutive string literals, or as one
    colon-separated literal, in a C source or header."""
    text = _COMMENTS.sub("", text)
    found = [[d.rstrip("/") for d in re.findall(r'"([^"]*)"', run)]
             for run in (m.group(0) for m in _LITERAL_LIST.finditer(text))]
    found += [m.group(1).split(":") for m in _COLON_LIST.finditer(text)]
    return found


def disagreements(files: dict[str, str], default: list[str]) -> list[str]:
    bad = []
    for path, text in sorted(files.items()):
        for dirs in lists_in(text):
            if dirs != default[:len(dirs)]:
                bad.append(f"{path}: {dirs} is not a prefix of {default}")
    return bad


def _tracked_sources() -> dict[str, str]:
    files = {}
    for path in _git("ls-files", "*.c", "*.h").splitlines():
        if path.startswith(SCANNED):
            files[path] = _git("show", f":{path}")
    return files


def test_every_hard_coded_list_of_app_directories_follows_the_shells_path():
    default = default_path(_git("show", f":{SHELL_SOURCE}"))
    assert default == list(KNOWN)
    files = _tracked_sources()
    assert not disagreements(files, default)


def test_the_scan_sees_the_lists_it_is_meant_to_police():
    files = _tracked_sources()
    seen = {path for path, text in files.items() if lists_in(text)}
    assert "kernel/duneos_loader/src/loader.c" in seen
    assert len(seen) >= 4


def test_a_reversed_list_is_caught_and_a_prefix_passes(tmp_path):
    default = list(KNOWN)
    reversed_list = tmp_path / "reversed.c"
    reversed_list.write_text('static const char *const d[] = { "/sd/apps", "/sd/bin", "/bin" };\n')
    reversed_colon = tmp_path / "colon.h"
    reversed_colon.write_text('#define P "/sd/apps:/bin"\n')
    prefix = tmp_path / "prefix.c"
    prefix.write_text('static const char *const d[] = {\n  "/bin",\n  "/sd/bin",\n  NULL,\n};\n')
    same = tmp_path / "same.c"
    same.write_text('#define P "/bin:/sd/bin:/sd/apps"\n')
    skipping = tmp_path / "skipping.c"
    skipping.write_text('static const char *d[] = { "/bin", "/sd/apps" };\n')
    commented = tmp_path / "commented.c"
    commented.write_text('/* { "/sd/apps", "/bin" } */\n')

    def run(path):
        return disagreements({path.name: path.read_text()}, default)

    assert run(reversed_list) and run(reversed_colon) and run(skipping)
    assert not run(prefix) and not run(same) and not run(commented)


def test_the_default_is_read_from_the_shells_macros():
    source = ('#define BIN_DIR       "/sd/bin"\n#define FLASH_BIN_DIR "/bin"\n'
              '#define SD_APPS_DIR   "/sd/apps"\n'
              '#define DEFAULT_PATH  FLASH_BIN_DIR ":" BIN_DIR ":" SD_APPS_DIR\n')
    assert default_path(source) == ["/bin", "/sd/bin", "/sd/apps"]
