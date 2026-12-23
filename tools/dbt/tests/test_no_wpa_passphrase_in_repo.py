"""NET-SVC-01 AC25 - no WiFi credential in the tree.

A `wpa_passphrase=` line, or a file named hostapd.conf, dnsmasq.conf or interfaces, under
boards/, profiles/, tests/board/ or apps/ would ship a passphrase or a network policy with
an image. Reads the git index (LEG-38). C sources are not config files: the parsers and the
Settings model name the key in a string, and are skipped.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SCANNED = ("boards/", "profiles/", "tests/board/", "apps/")
FORBIDDEN_NAMES = {"hostapd.conf", "dnsmasq.conf", "interfaces"}
CODE_SUFFIXES = {".c", ".h", ".cmake", ".py"}
KEY_LINE = re.compile(r"wpa_passphrase\s*=")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True,
                          check=True).stdout.decode(errors="replace")


def violations(files):
    """files maps a tracked path to its text."""
    bad = []
    for path, text in sorted(files.items()):
        if not path.startswith(SCANNED):
            continue
        if Path(path).name in FORBIDDEN_NAMES:
            bad.append(f"{path}: a network configuration file ships in the tree")
        if Path(path).suffix in CODE_SUFFIXES:
            continue
        for n, line in enumerate(text.splitlines(), 1):
            if KEY_LINE.search(line):
                bad.append(f"{path}:{n}: wpa_passphrase= in a tracked file")
    return bad


def _tracked_text():
    out = {}
    for path in _git("ls-files", "--", *SCANNED).split("\n"):
        if not path:
            continue
        sha = _git("ls-files", "-s", "--", path).split()[1]
        out[path] = _git("cat-file", "blob", sha)
    return out


def test_no_passphrase_or_network_file_is_tracked():
    assert violations(_tracked_text()) == []


def test_the_scan_sees_a_passphrase_line():
    bad = violations({"tests/board/leak.yaml": "- run: echo wpa_passphrase=hunter22 >> /data/x\n"})
    assert bad == ["tests/board/leak.yaml:1: wpa_passphrase= in a tracked file"]


def test_the_scan_sees_a_network_file():
    for name in ("hostapd.conf", "dnsmasq.conf", "interfaces"):
        bad = violations({f"boards/m5stack-cardputer/etc/{name}": ""})
        assert len(bad) == 1, name


def test_the_scan_skips_code_and_other_trees():
    assert violations({"apps/system/hostapd/hostapd.c": 'if (!strcmp(k, "wpa_passphrase=")) {}',
                       "docs/dev/reference/hostapd-conf.md": "wpa_passphrase=example1"}) == []
