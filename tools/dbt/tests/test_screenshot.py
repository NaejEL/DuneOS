"""SHOTS-01 — `dbt screenshot`: the .shot reader, the PNG writer and the online flow.

Files live in tmp_path; the board and the SD card are fakes injected through the
module's seams. The CLI is entered through dbt.cli.main(), never as a subprocess.
"""
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, screenshot as S  # noqa: E402
from dbt import serial_ports as SP  # noqa: E402
from dbt.sdtarget import DeployError  # noqa: E402


def make(w, h, pixels=None, *, order=0, rotation=0, flags=0, magic=b"DSHT",
         version=1, fmt=1, size_delta=0):
    body = pixels if pixels is not None else bytes(w * h * 2)
    body = body + bytes(size_delta) if size_delta >= 0 else body[:size_delta]
    return struct.pack("<4sBBBBHHHH", magic, version, fmt, order, rotation,
                       w, h, flags, 0) + body


def px(*values, order=0):
    fmt = "<H" if order == 0 else ">H"
    return b"".join(struct.pack(fmt, v) for v in values)


def rows_of(png):
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, ihdr = 8, b"", None
    while pos < len(png):
        (n,) = struct.unpack(">I", png[pos:pos + 4])
        kind, body = png[pos + 4:pos + 8], png[pos + 8:pos + 8 + n]
        (crc,) = struct.unpack(">I", png[pos + 8 + n:pos + 12 + n])
        assert crc == zlib.crc32(kind + body) & 0xFFFFFFFF, kind
        if kind == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    w, h, depth, ctype, _, _, _ = ihdr
    assert (depth, ctype) == (8, 2)
    raw = zlib.decompress(idat)
    stride = 1 + w * 3
    assert len(raw) == h * stride
    rows = []
    for y in range(h):
        line = raw[y * stride:(y + 1) * stride]
        assert line[0] == 0
        rows.append([tuple(line[1 + 3 * x:4 + 3 * x]) for x in range(w)])
    return w, h, rows


# --- AC1 ---------------------------------------------------------------------

def test_valid_header_parses():
    s = S.parse(make(3, 2, order=1, rotation=2, flags=1))
    assert (s.width, s.height, s.byte_order, s.rotation, s.flags) == (3, 2, 1, 2, 1)


@pytest.mark.parametrize("kwargs, word", [
    ({"magic": b"XXXX"}, "magic"),
    ({"version": 2}, "version"),
    ({"fmt": 2}, "pixel format"),
    ({"rotation": 4}, "rotation"),
    ({"size_delta": 2}, "size"),
    ({"size_delta": -2}, "size"),
])
def test_header_defects_are_named(kwargs, word):
    with pytest.raises(S.ShotError, match=word):
        S.parse(make(3, 2, **kwargs))


def test_truncated_header_is_refused():
    with pytest.raises(S.ShotError, match="truncated"):
        S.parse(b"DSHT")


# --- AC2 ---------------------------------------------------------------------

@pytest.mark.parametrize("value, rgb", [
    (0xF800, (255, 0, 0)), (0x07E0, (0, 255, 0)), (0x001F, (0, 0, 255)),
    (0x8410, (132, 130, 132)),
])
def test_known_pixels(value, rgb):
    for order in (0, 1):
        png = S.convert(make(1, 1, px(value, order=order), order=order))
        assert rows_of(png)[2] == [[rgb]]


def test_red_in_both_byte_orders_from_raw_bytes():
    assert rows_of(S.convert(make(1, 1, b"\x00\xF8", order=0)))[2] == [[(255, 0, 0)]]
    assert rows_of(S.convert(make(1, 1, b"\xF8\x00", order=1)))[2] == [[(255, 0, 0)]]


# --- AC3 ---------------------------------------------------------------------

A, B, C, D, E, F = 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0x8410
NAME = {(255, 0, 0): "A", (0, 255, 0): "B", (0, 0, 255): "C", (255, 255, 255): "D",
        (0, 0, 0): "E", (132, 130, 132): "F"}


def picture(png):
    w, h, rows = rows_of(png)
    return w, h, ["".join(NAME[p] for p in r) for r in rows]


@pytest.mark.parametrize("rotation, want", [
    (0, (3, 2, ["ABC", "DEF"])),
    (1, (2, 3, ["DA", "EB", "FC"])),
    (2, (3, 2, ["FED", "CBA"])),
    (3, (2, 3, ["CF", "BE", "AD"])),
])
def test_rotation(rotation, want):
    png = S.convert(make(3, 2, px(A, B, C, D, E, F), rotation=rotation))
    assert picture(png) == want


# --- AC4 ---------------------------------------------------------------------

def test_scale_doubles_nearest_neighbour():
    png = S.convert(make(3, 2, px(A, B, C, D, E, F)), factor=2)
    assert picture(png) == (6, 4, ["AABBCC", "AABBCC", "DDEEFF", "DDEEFF"])


def test_crop_keeps_the_requested_pixels():
    png = S.convert(make(3, 2, px(A, B, C, D, E, F)), region=(1, 0, 2, 2))
    assert picture(png) == (2, 2, ["BC", "EF"])


def test_crop_is_taken_after_rotation():
    png = S.convert(make(3, 2, px(A, B, C, D, E, F), rotation=1), region=(0, 1, 2, 2))
    assert picture(png) == (2, 2, ["EB", "FC"])


def test_crop_outside_is_refused():
    with pytest.raises(S.ShotError, match="outside"):
        S.convert(make(3, 2), region=(2, 0, 2, 1))


def test_crop_outside_exits_non_zero_from_the_cli(tmp_path):
    f = tmp_path / "a.shot"
    f.write_bytes(make(3, 2))
    with pytest.raises(SystemExit) as exc:
        cli.main(["screenshot", "--from", str(f), "--out", str(tmp_path / "o.png"),
                  "--crop", "5,5,2,2"])
    assert "outside" in str(exc.value.code)
    assert not (tmp_path / "o.png").exists()


# --- AC5 ---------------------------------------------------------------------

def test_png_structure():
    w, h, rows = rows_of(S.convert(make(2, 2, px(A, B, C, D))))
    assert (w, h) == (2, 2)
    assert rows == [[(255, 0, 0), (0, 255, 0)], [(0, 0, 255), (255, 255, 255)]]


def _index_text(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_screenshot_module_has_no_imaging_library():
    text = _index_text("tools/dbt/screenshot.py")
    assert not re.search(r"^\s*(import|from)\s+PIL\b", text, re.MULTILINE)


# --- AC6 ---------------------------------------------------------------------

def test_cli_converts_a_local_file(tmp_path):
    f, p = tmp_path / "a.shot", tmp_path / "o.png"
    f.write_bytes(make(3, 2, px(A, B, C, D, E, F)))
    assert cli.main(["screenshot", "--from", str(f), "--out", str(p)]) in (None, 0)
    assert picture(p.read_bytes()) == (3, 2, ["ABC", "DEF"])


def test_cli_corrupt_file_exits_non_zero_without_output(tmp_path):
    f, p = tmp_path / "a.shot", tmp_path / "o.png"
    f.write_bytes(make(3, 2, magic=b"NOPE"))
    with pytest.raises(SystemExit) as exc:
        cli.main(["screenshot", "--from", str(f), "--out", str(p)])
    assert exc.value.code not in (None, 0)
    assert not p.exists()


def test_cli_default_name_follows_the_file(tmp_path, monkeypatch):
    f = tmp_path / "snake-2.shot"
    f.write_bytes(make(1, 1))
    monkeypatch.chdir(tmp_path)
    cli.main(["screenshot", "--from", str(f)])
    assert (tmp_path / "snake-2.png").is_file()


# --- AC7 ---------------------------------------------------------------------

class Clock:
    def __init__(self):
        self.t = 0.0
        self.slept = []

    def monotonic(self):
        return self.t

    def sleep(self, s):
        self.slept.append(s)
        self.t += s


class FakeSerial:
    """Echoes each command, then answers the ones in `replies`."""

    def __init__(self, replies):
        self.replies = replies
        self.sent = []
        self.out = b""
        self.closed = False

    def write(self, data):
        cmd = data.decode().strip()
        self.sent.append(cmd)
        self.out += cmd.encode() + b"\r\n"
        if cmd in self.replies:
            self.out += self.replies[cmd].encode() + b"\r\n"

    def read(self, n):
        chunk, self.out = self.out[:n], self.out[n:]
        return chunk

    def close(self):
        self.closed = True


class FakeTarget:
    def __init__(self, files):
        self.files = files
        self.asked = []
        self.released = False

    def get_file(self, rel):
        self.asked.append(rel)
        if rel not in self.files:
            raise DeployError(f"{rel} not found")
        return self.files[rel]

    def release(self):
        self.released = True


LAUNCH = "snake > /dev/null 2>&1 &"


def online(tmp_path, replies, files, argv):
    clock = Clock()
    ser = FakeSerial(replies)
    target = FakeTarget(files)
    seams = S.Seams(resolve_port=lambda p: SP.Resolution(device="/dev/ttyACM9"),
                    serial_factory=lambda dev, rate: ser,
                    open_target=lambda args: target,
                    sleep=clock.sleep, monotonic=clock.monotonic, say=lambda *_: None)
    parser_args = SimpleNamespace(app=None, out=str(tmp_path / "o.png"), scale=1,
                                  crop=None, delay=3.0, port=None, from_file=None,
                                  to=None, mtp=None)
    parser_args.__dict__.update(argv)
    return ser, target, clock, seams, parser_args


def test_online_flow_orders_commands_and_fetches(tmp_path):
    shot = make(2, 1, px(A, B))
    ser, target, clock, seams, args = online(
        tmp_path,
        {"shot arm": "shot: armed", LAUNCH: "[1] 42",
         "shot snake": "shot: wrote /sd/shots/snake-1.shot"},
        {"shots/snake-1.shot": shot}, {"app": "snake"})
    S.cmd_screenshot(args, seams)
    assert ser.sent == ["shot arm", LAUNCH, "shot snake"]
    assert target.asked == ["shots/snake-1.shot"]
    assert 3.0 in clock.slept
    assert ser.closed and target.released
    assert picture((tmp_path / "o.png").read_bytes()) == (2, 1, ["AB"])


def test_online_without_app_uses_screen_stem(tmp_path):
    ser, target, _, seams, args = online(
        tmp_path,
        {"shot arm": "shot: armed",
         "shot screen": "shot: wrote /sd/shots/screen-3.shot"},
        {"shots/screen-3.shot": make(1, 1)}, {"out": None})
    import os
    old = os.getcwd()
    os.chdir(tmp_path)
    try:
        S.cmd_screenshot(args, seams)
    finally:
        os.chdir(old)
    assert ser.sent == ["shot arm", "shot screen"]
    assert (tmp_path / "screen-3.png").is_file()


def test_online_board_error_is_reported(tmp_path):
    ser, target, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: "[1] 42",
                   "shot snake": "shot: error: not armed"},
        {}, {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "not armed" in str(exc.value.code)
    assert ser.sent[-1] == "shot off"
    assert target.asked == []


def test_online_arm_error_stops_before_launching(tmp_path):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: error: Input/output error"}, {}, {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "Input/output error" in str(exc.value.code)
    assert ser.sent == ["shot arm"]


def test_online_timeout_is_reported(tmp_path):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: "[1] 42"}, {},
        {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "no answer from `shot snake`" in str(exc.value.code)
    assert not (tmp_path / "o.png").exists()
    assert ser.sent[-1] == "shot off"


def test_success_does_not_send_shot_off(tmp_path):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: "[1] 42",
                   "shot snake": "shot: wrote /sd/shots/snake-1.shot"},
        {"shots/snake-1.shot": make(1, 1)}, {"app": "snake"})
    S.cmd_screenshot(args, seams)
    assert "shot off" not in ser.sent


def test_the_launch_line_is_a_background_job_with_its_output_discarded():
    assert LAUNCH == "snake > /dev/null 2>&1 &"


@pytest.mark.parametrize("answer", ["snake: not found", "shell: too many jobs"])
def test_app_that_did_not_start_fails_loudly(tmp_path, answer):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: answer}, {},
        {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "did not start" in str(exc.value.code) and answer in str(exc.value.code)
    assert ser.sent == ["shot arm", LAUNCH, "shot off"]
    assert not (tmp_path / "o.png").exists()


@pytest.mark.parametrize("answer", ["[1] 7", "[3] 12345"])
def test_any_job_line_counts_as_started(tmp_path, answer):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: answer,
                   "shot snake": "shot: wrote /sd/shots/snake-1.shot"},
        {"shots/snake-1.shot": make(1, 1)}, {"app": "snake"})
    S.cmd_screenshot(args, seams)
    assert ser.sent == ["shot arm", LAUNCH, "shot snake"]


def test_the_echo_of_the_launch_line_is_not_taken_for_an_answer(tmp_path):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed"}, {}, {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "no answer from" in str(exc.value.code)


def test_run_with_no_answer_fails_and_disarms(tmp_path):
    ser, _, _, seams, args = online(tmp_path, {"shot arm": "shot: armed"}, {},
                                    {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert f"no answer from `{LAUNCH}`" in str(exc.value.code)
    assert ser.sent[-1] == "shot off"


def test_ctrl_c_disarms_the_board(tmp_path):
    ser, _, clock, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", LAUNCH: "[1] 42"}, {},
        {"app": "snake"})

    def interrupted(_):
        raise KeyboardInterrupt
    seams.sleep = interrupted
    with pytest.raises(KeyboardInterrupt):
        S.cmd_screenshot(args, seams)
    assert ser.sent[-1] == "shot off" and ser.closed


def test_online_arm_timeout_is_an_error(tmp_path):
    ser, _, _, seams, args = online(tmp_path, {}, {}, {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "no answer from `shot arm`" in str(exc.value.code)
    assert ser.sent == ["shot arm"]


def test_online_unexpected_arm_reply_is_an_error(tmp_path):
    ser, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: something else"}, {}, {"app": "snake"})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "unexpected answer" in str(exc.value.code)
    assert ser.sent == ["shot arm"]


@pytest.mark.parametrize("path", [
    "/sd/shots/../etc/x-1.shot", "/sd/other/screen-1.shot", "/sd/shots/a/b-1.shot",
    "/sd/shots/screen-1.png", "/sd/shots/..-1.shot", "/tmp/shots/screen-1.shot",
    "/sd/shots/screen.shot",
])
def test_online_unsafe_path_from_board_is_refused(tmp_path, path):
    _, target, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed", "shot screen": f"shot: wrote {path}"},
        {}, {})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "unexpected answer" in str(exc.value.code)
    assert target.asked == []


def test_online_missing_file_is_reported(tmp_path):
    _, _, _, seams, args = online(
        tmp_path, {"shot arm": "shot: armed",
                   "shot screen": "shot: wrote /sd/shots/screen-1.shot"}, {}, {})
    with pytest.raises(SystemExit) as exc:
        S.cmd_screenshot(args, seams)
    assert "not found" in str(exc.value.code)


# --- AC9 ---------------------------------------------------------------------

def test_header_constants_match_the_kernel_header():
    text = _index_text("kernel/duneos_kernel/include/duneos/shot_format.h")
    assert f'#define SHOT_MAGIC        "{S.MAGIC.decode()}"' in text
    assert re.search(rf"#define SHOT_VERSION\s+{S.VERSION}\b", text)
    assert re.search(rf"#define SHOT_FMT_RGB565\s+{S.FMT_RGB565}\b", text)
    assert re.search(rf"#define SHOT_HEADER_SIZE\s+{S.HEADER_SIZE}\b", text)
    assert re.search(r"_Static_assert\(SHOT_HEADER_SIZE == 16,", text)
    assert re.search(rf"#define SHOT_FLAG_MIRROR\s+0x{S.FLAG_MIRROR:04X}u", text)
