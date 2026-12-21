"""PORT-P4-03 — the ST7701S init table of lib/st7701 against the fixture transcribed
from its cited source (ESPHome PR #12068, commit b4b98505), byte for byte.

The C unit is read as text: its rows are `{ cmd, n, delay, (const uint8_t[]){...} }`.
tests/host/test_st7701_init.c holds the compiled table to the same fixture.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
UNIT = REPO_ROOT / "lib" / "st7701" / "st7701_init.c"
HEADER = REPO_ROOT / "lib" / "st7701" / "include" / "duneos" / "st7701.h"
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "st7701_guition_init.txt"

ROW = re.compile(
    r"\{\s*(0x[0-9A-Fa-f]{2}|ST7701_\w+),\s*(\d+),\s*(\w+),\s*"
    r"(?:NULL|\(const uint8_t\[\]\)\{([^}]*)\})\s*\}")
NAMED = {"ST7701_SLPOUT": 0x11, "ST7701_DISPON": 0x29}
DELAYS = {"ST7701_SLPOUT_MS": 120, "ST7701_DISPON_MS": 20}


def encoded_table():
    rows = []
    for m in ROW.finditer(UNIT.read_text(encoding="utf-8")):
        cmd = NAMED[m.group(1)] if m.group(1) in NAMED else int(m.group(1), 16)
        delay = DELAYS[m.group(3)] if m.group(3) in DELAYS else int(m.group(3))
        params = [int(b, 16) for b in re.findall(r"0x[0-9A-Fa-f]{2}", m.group(4) or "")]
        assert int(m.group(2)) == len(params), f"row 0x{cmd:02X} counts the wrong length"
        rows.append((cmd, params, delay))
    return rows


def fixture_table():
    rows = []
    for line in FIXTURE.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        delay, bytes_ = 0, []
        for tok in line.split():
            if tok.startswith("delay="):
                delay = int(tok[6:])
            else:
                bytes_.append(int(tok, 16))
        rows.append((bytes_[0], bytes_[1:], delay))
    return rows


def test_the_encoded_table_is_the_fixture_byte_for_byte():
    assert encoded_table() == fixture_table()


def test_the_fixture_cites_its_source():
    head = FIXTURE.read_text(encoding="utf-8").split("\n\n")[0]
    assert "esphome" in head.lower()
    assert "b4b98505baed1fea37c1e2e5da11c2c8ea7d2e26" in head
    assert "#12068" in head
    assert "SBS" in head
    assert "b4b98505baed1fea37c1e2e5da11c2c8ea7d2e26" in HEADER.read_text(encoding="utf-8")


def test_the_table_ends_with_page_zero_then_sleep_out_then_display_on():
    rows = encoded_table()
    assert rows[-3] == (0xFF, [0x77, 0x01, 0x00, 0x00, 0x00], 0)
    assert rows[-2][0] == 0x11 and rows[-2][2] >= 120
    assert rows[-1][0] == 0x29 and rows[-1][2] >= 20
    assert [r for r in rows[:-3] if r[0] in (0x11, 0x29)] == []


def test_the_table_has_no_colour_mode_entry():
    assert [r for r in encoded_table() if r[0] == 0x3A] == []
