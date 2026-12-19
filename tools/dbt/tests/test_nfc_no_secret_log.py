"""NFC-02 — a Wi-Fi network key, an NDEF payload or a dictionary key reaches
the screen of the `nfc` app and nothing else (AC8, AC16).

The app has no log call at all, so the check is stronger than the spec's: no
line of its sources calls a logger, and the NDEF parser cannot log either.
Read from the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

LOG_CALL = re.compile(r"\b(klog\w*|dlog\w*|duneos_log\w*|dprintf)\s*\(|write\s*\(\s*(2|STDERR_FILENO)\b")
SECRET = re.compile(r"wifi\.key|network_key|net_key|key\[|\bpsk\b|payload|\.text\b|\.ssid\b")


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _sources(pathspec):
    return [p for p in _git("ls-files", "--", pathspec).splitlines()
            if p.endswith(".c")]


def test_app_has_no_log_call():
    files = _sources("apps/user/nfc")
    assert files
    for path in files:
        for n, line in enumerate(_git("show", f":{path}").splitlines(), 1):
            assert not LOG_CALL.search(line), f"{path}:{n}: {line.strip()}"


def test_no_logging_line_names_a_secret():
    files = _sources("apps/user/nfc") + _sources("sdk/nfc")
    for path in files:
        for n, line in enumerate(_git("show", f":{path}").splitlines(), 1):
            if LOG_CALL.search(line):
                assert not SECRET.search(line), f"{path}:{n}: {line.strip()}"


def test_ndef_parser_cannot_log():
    parsers = [p for p in _sources("sdk/nfc") if Path(p).name.startswith("nfc_ndef")]
    assert parsers
    for path in parsers:
        text = _git("show", f":{path}")
        assert not re.search(r"klog|dlog|dprintf|write\(", text), path
