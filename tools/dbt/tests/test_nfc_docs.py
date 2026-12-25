"""NFC-02 — the claims the code stopped making and the page that states the limits (AC20).

Read from the git index (LEG-38): tracked content, never the working tree of
one machine.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_pn532_header_is_no_longer_read_only():
    header = _text("sdk/nfc/include/duneos/pn532.h")
    assert not re.search(r"read[- ]only|read side", header, re.IGNORECASE)


def test_user_page_states_the_pn532_limits():
    page = _text("apps/user/nfc/README.md")
    assert "ISO15693" in page
    assert "125 kHz" in page
    assert "cannot be emulated" in page
    assert "08 xx xx xx" in page


def test_user_page_covers_write_emulate_and_probe():
    page = _text("apps/user/nfc/README.md")
    for heading in ("## Write to a magic card", "## Emulate NDEF"):
        assert heading in page
    assert "nfc probe" in page


def test_app_lists_the_write_emulate_and_probe_sources():
    manifest = _text("apps/user/nfc/duneos.yaml")
    for source in ("nfc_write.c", "nfc_emulate.c", "nfc_probe.c"):
        assert f"$SDK/nfc/{source}" in manifest
