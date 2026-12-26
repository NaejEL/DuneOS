"""The `imu` capability, the `imu.axes` board key and what boardgen emits for them.

Every board.yaml is built in tmp_path from the tracked file's content, so nothing here
reads a generated artefact.
"""

import copy
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen, capabilities  # noqa: E402
from dbt.tests.bspgen_stamp import masked_output  # noqa: E402
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402

SDK = REPO_ROOT / "sdk"


def _core():
    with open(REPO_ROOT / "boards" / "m5stack-core" / "board.yaml", encoding="utf-8") as f:
        return yaml.safe_load(f)["board"]


def _write_board(tmp_path, board):
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump({"board": board}), encoding="utf-8")
    return path


def _load(path):
    with open(path, encoding="utf-8") as f:
        return yaml.safe_load(f)


def _header(board):
    return boardgen.generate({"board": board}, board["name"], ["imu"])


def _with_axes(axes):
    b = copy.deepcopy(_core())
    b["imu"]["axes"] = axes
    return b


# --- AC4 -------------------------------------------------------------------

def test_imu_capability_resolves_to_the_generic_file_and_the_chip_backend(tmp_path):
    cfg = _load(_write_board(tmp_path, _core()))
    got = capabilities.resolve(["imu"], cfg, SDK)
    assert got == [SDK / "sensor" / "imu.c", SDK / "sensor" / "libmpu9250.c"]
    assert all(p.exists() for p in got)


def test_a_board_without_imu_lacks_the_capability(tmp_path):
    board = copy.deepcopy(_core())
    del board["imu"]
    cfg = _load(_write_board(tmp_path, board))
    with pytest.raises(capabilities.CapabilityMissing):
        capabilities.resolve(["imu"], cfg, SDK)


# --- AC5 -------------------------------------------------------------------

def test_the_axes_macro_follows_the_axes_key():
    header = _header(_with_axes({"x": "-y", "y": "+z", "z": "+x"}))
    # board X = -chip Y (index 1), board Y = +chip Z (2), board Z = +chip X (0)
    want = r"^#define DUNEOS_IMU_AXES_INIT\s+\{ \{ 1, -1 \}, \{ 2, 1 \}, \{ 0, 1 \} \}$"
    assert re.search(want, header, re.M)


def test_a_board_without_axes_emits_no_axes_macro():
    board = copy.deepcopy(_core())
    del board["imu"]["axes"]
    header = _header(board)
    assert "DUNEOS_IMU_ADDR" in header
    assert "DUNEOS_IMU_AXES" not in header


@pytest.mark.parametrize("axes,needle", [
    ({"x": "+x", "y": "+x", "z": "+z"}, "imu.axes"),          # x used twice
    ({"x": "+x", "y": "+y"}, "imu.axes.z"),                   # z missing
    ({"x": "+x", "y": "y", "z": "+z"}, "imu.axes.y"),         # no sign
    ({"x": "+x", "y": "+y", "z": "+w"}, "imu.axes.z"),        # not an axis
    ({"x": "+x", "y": "+y", "z": "+z", "w": "+x"}, "imu.axes.w"),
    ("identity", "imu.axes"),
])
def test_a_map_that_is_not_a_signed_permutation_is_refused(axes, needle, capsys):
    board = _with_axes(axes)
    with pytest.raises(SystemExit) as exc:
        _header(board)
    assert needle in capsys.readouterr().err + str(exc.value.code)


def test_every_other_board_header_carries_no_imu_line():
    for path in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        if path.parent.name == "m5stack-core":
            continue
        board = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
        header = boardgen.generate({"board": board}, board["name"], [])
        assert "DUNEOS_IMU" not in header, path.parent.name


def _other_boards():
    out = []
    for path in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        if path.parent.name != "m5stack-core" and path.parent.name not in ARM_BOARDS:
            out.append(path)
    return out


def _before_imu_block(board, lines):
    """What `_imu_block` emitted before `imu.axes`: the driver, the bus and the address."""
    imu = boardgen.board_facts.imu(board)
    if imu is None:
        return
    lines.append(f"/* ----- imu ({imu['type']}, userspace) ----- */")
    lines.append(f'#define DUNEOS_IMU_DRIVER            "{imu["type"]}"')
    lines.append(f'#define DUNEOS_IMU_I2C_DEV           "/dev/i2c-{imu["i2c_id"]}"')
    lines.append(f"#define DUNEOS_IMU_ADDR              {imu['addr']:#04x}")
    lines.append("")


def test_every_other_board_header_is_byte_identical_to_the_one_before_axes(monkeypatch):
    every_capability = list(boardgen.CAPABILITY_TO_BLOCKS)
    after = {}
    for path in _other_boards():
        board = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
        assert "imu" not in board, path.parent.name
        after[path] = boardgen.generate({"board": board}, board["name"], every_capability)
    monkeypatch.setattr(boardgen, "_imu_block", _before_imu_block)
    monkeypatch.setitem(boardgen.CAPABILITY_TO_BLOCKS, "imu", (_before_imu_block,))
    monkeypatch.setattr(boardgen.board_facts, "imu_axes", lambda node: None)
    assert after
    for path, header in after.items():
        board = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
        before = boardgen.generate({"board": board}, board["name"], every_capability)
        assert header.encode() == before.encode(), path.parent.name


_BSPGEN_AT = (
    "import datetime, runpy, sys\n"
    "sys.path.insert(0, sys.argv[1])\n"
    "from dbt import board_facts\n"
    "if sys.argv[2] == 'without-axes':\n"
    "    board_facts.imu_axes = lambda node: None\n"
    "_real = datetime.datetime\n"
    "_at = _real.fromisoformat(sys.argv[3])\n"
    "class _Clock(_real):\n"
    "    @classmethod\n"
    "    def now(cls, tz=None):\n"
    "        return _at.astimezone(tz) if tz else _at.replace(tzinfo=None)\n"
    "datetime.datetime = _Clock\n"
    "sys.argv = sys.argv[4:]\n"
    "runpy.run_path(sys.argv[0], run_name='__main__')\n"
)

_STAMP = re.compile(rb"Generated by duneos-bspgen on [0-9: -]+ UTC")


def _run_bspgen(variant, when, path, out):
    return subprocess.run(
        [sys.executable, "-c", _BSPGEN_AT, str(REPO_ROOT / "tools"), variant, when,
         str(REPO_ROOT / "tools" / "duneos-bspgen.py"), str(path), "--out", str(out)],
        capture_output=True)


def _masked(path):
    return _STAMP.sub(b"Generated by duneos-bspgen on <stamp>", path.read_bytes())


def test_every_other_board_bspgen_output_is_byte_identical_without_the_axes_path(tmp_path):
    names = ("board_config.h", "sdkconfig.board", "partitions.csv", "idf_target.txt")
    checked = 0
    for path in _other_boards():
        now, before = tmp_path / path.parent.name / "now", tmp_path / path.parent.name / "before"
        now.mkdir(parents=True)
        before.mkdir(parents=True)
        # The two runs sit on either side of a minute boundary, as two runs of a
        # slow machine can: only the stamp line may differ.
        a = _run_bspgen("with-axes", "2026-12-22T12:00:59+00:00", path, now / "board_config.h")
        b = _run_bspgen("without-axes", "2026-12-22T12:01:00+00:00", path, before / "board_config.h")
        assert a.returncode == b.returncode, path.parent.name
        if a.returncode != 0:
            continue
        assert b"12:00 UTC" in (now / "board_config.h").read_bytes(), path.parent.name
        assert b"12:01 UTC" in (before / "board_config.h").read_bytes(), path.parent.name
        for name in names:
            assert _masked(now / name) == _masked(before / name), (path.parent.name, name)
        checked += 1
    assert checked > 0


def test_the_core_header_is_identical_but_for_the_axis_lines():
    with_axes = _header(_core())
    plain = copy.deepcopy(_core())
    del plain["imu"]["axes"]
    stripped = "\n".join(line for line in with_axes.splitlines()
                         if "DUNEOS_IMU_AXES" not in line)
    assert stripped == "\n".join(_header(plain).splitlines())


# --- AC7 -------------------------------------------------------------------

def _bspgen(board_yaml, out):
    return subprocess.run(
        [sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"), str(board_yaml),
         "--out", str(out)], capture_output=True)


def test_the_core_board_declares_an_identity_axes_map():
    assert _core()["imu"]["axes"] == {"x": "+x", "y": "+y", "z": "+z"}


def test_bspgen_accepts_the_core_with_axes_and_output_does_not_depend_on_them(tmp_path):
    with_axes = tmp_path / "a" / "board.yaml"
    without = tmp_path / "b" / "board.yaml"
    for path, board in ((with_axes, _core()), (without, _core())):
        path.parent.mkdir()
        if path is without:
            board = copy.deepcopy(board)
            del board["imu"]["axes"]
        _write_board(path.parent, board)
    out_a, out_b = tmp_path / "a" / "board_config.h", tmp_path / "b" / "board_config.h"
    proc = _bspgen(with_axes, out_a)
    assert proc.returncode == 0, proc.stderr.decode(errors="replace")
    assert _bspgen(without, out_b).returncode == 0
    for name in ("board_config.h", "sdkconfig.board", "partitions.csv", "idf_target.txt"):
        assert (masked_output(name, (tmp_path / "a" / name).read_bytes())
                == masked_output(name, (tmp_path / "b" / name).read_bytes()))


def test_bspgen_refuses_a_bad_axes_map(tmp_path, capsys):
    board = _with_axes({"x": "+x", "y": "+x", "z": "+z"})
    path = _write_board(tmp_path, board)
    proc = _bspgen(path, tmp_path / "board_config.h")
    assert proc.returncode != 0
    assert "imu.axes" in proc.stderr.decode(errors="replace")
