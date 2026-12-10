"""DBT-INFO-01: `dbt info` footprint parse of `readelf -S --wide` rows."""

import sys
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from dbt import cli  # noqa: E402
from dbt.elfinfo import section_footprint  # noqa: E402

HEADER = """\
There are 12 section headers, starting at offset 0x108e0:

Section Headers:
  [Nr] Name              Type            Addr     Off    Size   ES Flg Lk Inf Al
  [ 0]                   NULL            00000000 000000 000000 00      0   0  0
"""

LEGEND = """\
Key to Flags:
  W (write), A (alloc), X (execute), M (merge), S (strings), I (info),
  L (link order), O (extra OS processing required), G (group), T (TLS),
  C (compressed), x (unknown), o (OS specific), E (exclude),
  D (mbind), p (processor specific)
"""


def _row(index, name, size, off=0x34, typ="PROGBITS", flg="AX"):
    return (f"  [{index:>2}] {name:<17} {typ:<15} 00000000 {off:06x} "
            f"{size:06x} 00 {flg:>3}  0   0  4\n")


# Off values deliberately differ from every Size: the old parse read Off.
SINGLE_DIGIT = (HEADER
                + _row(1, ".text", 0x3690, off=0x000034)
                + _row(2, ".literal", 0x0120, off=0x0036c4)
                + _row(3, ".data", 0x0018, off=0x0037e4, flg="WA")
                + _row(4, ".bss", 0x2ddc, off=0x0037fc, typ="NOBITS", flg="WA")
                + _row(5, ".rodata", 0x062e, off=0x0037fc, flg="A")
                + _row(6, ".symtab", 0x0d80, off=0x006bc0, typ="SYMTAB", flg="")
                + LEGEND)
SINGLE_DIGIT_EXPECTED = {"text": 0x3690 + 0x0120, "data": 0x0018,
                         "rodata": 0x062e, "bss": 0x2ddc}


def test_single_digit_indices():
    assert section_footprint(SINGLE_DIGIT) == SINGLE_DIGIT_EXPECTED


def test_multi_digit_indices():
    text = (HEADER
            + _row(12, ".text", 0x1234, off=0x40)
            + _row(123, ".rodata", 0x0567, off=0x1300, flg="A")
            + _row(1234, ".bss", 0x0089, off=0x1900, typ="NOBITS", flg="WA")
            + LEGEND)
    assert section_footprint(text) == {"text": 0x1234, "data": 0,
                                       "rodata": 0x0567, "bss": 0x0089}


def test_mixed_index_widths():
    text = (HEADER
            + _row(1, ".text", 0x0100, off=0x40)
            + _row(2, ".data", 0x0010, off=0x140, flg="WA")
            + _row(10, ".text.x", 0x0200, off=0x150)
            + _row(11, ".literal.x", 0x0004, off=0x350)
            + _row(12, ".data.y", 0x0020, off=0x354, flg="WA")
            + LEGEND)
    assert section_footprint(text) == {"text": 0x0304, "data": 0x0030,
                                       "rodata": 0, "bss": 0}


def test_ignores_non_measured_rows():
    noise = (HEADER
             + _row(1, ".rela.text", 0x57cc, off=0x8378, typ="RELA", flg="I")
             + _row(2, ".rela.data", 0x0024, off=0x8400, typ="RELA", flg="I")
             + _row(3, ".text", 0x0000, off=0x34)
             + _row(4, ".data", 0x0000, off=0x34, flg="WA")
             + _row(5, ".xt.prop", 0x2af0, off=0x40d0, flg="")
             + _row(6, ".comment", 0x0390, off=0x3c98, flg="MS")
             + _row(13, ".symtab", 0x0d80, off=0x6bc0, typ="SYMTAB", flg="")
             + _row(14, ".strtab", 0x0a37, off=0x7940, typ="STRTAB", flg="")
             + _row(15, ".shstrtab", 0x008f, off=0x10850, typ="STRTAB", flg="")
             + "  [16] .broken            PROGBITS        00000000 000000 zzzzzz\n"
             + "  [17\n"
             + LEGEND)
    assert section_footprint(noise) == {"text": 0, "data": 0, "rodata": 0, "bss": 0}
    assert section_footprint(SINGLE_DIGIT + noise) == SINGLE_DIGIT_EXPECTED
    assert section_footprint("") == {"text": 0, "data": 0, "rodata": 0, "bss": 0}


def test_cmd_info_prints_parsed_footprint(tmp_path, monkeypatch, capsys):
    (tmp_path / "build").mkdir()
    (tmp_path / "build" / "app.elf").write_bytes(b"\x7fELF placeholder")
    (tmp_path / "duneos.yaml").write_text("name: probe\nversion: \"0.1.0\"\n")
    monkeypatch.chdir(tmp_path)

    plugin = types.SimpleNamespace(
        find_compiler=lambda arch, cpu: {"readelf": "readelf", "nm": "nm"})
    monkeypatch.setattr(cli, "get_board_plugin",
                        lambda: (plugin, "xtensa", "esp32s3", {}))
    calls = []

    def fake_run(cmd, capture=False):
        calls.append(list(cmd))
        if cmd[0] == "readelf" and cmd[1] == "-S":
            return SINGLE_DIGIT
        if cmd[0] == "nm":
            return "         U duneos_exit\n"
        return ""

    monkeypatch.setattr(cli, "run", fake_run)

    cli.main(["info"])
    out = capsys.readouterr().out

    exp = SINGLE_DIGIT_EXPECTED
    assert f"  .text + .literal : {exp['text']:>8} bytes" in out
    assert f"  .rodata          : {exp['rodata']:>8} bytes" in out
    assert f"  .data            : {exp['data']:>8} bytes" in out
    assert f"  .bss             : {exp['bss']:>8} bytes" in out
    flash = exp["text"] + exp["data"] + exp["rodata"]
    ram = exp["data"] + exp["bss"]
    assert f"  Total flash      : {flash:>8} bytes" in out
    assert f"  Total RAM        : {ram:>8} bytes" in out
    assert ["readelf", "-S", "--wide", str(tmp_path.resolve() / "build" / "app.elf")] in calls
