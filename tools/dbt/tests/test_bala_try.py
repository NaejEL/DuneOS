"""The recording reader (tools/bala_try.py) on made-up recordings: what it reads, what it says, how fast.

Nothing here touches a board: a recording is built row by row, and the board's serial shell is a fake that
answers `ls` and `cat`. The reader's file is a tool, not a dbt command, so it is imported, never run through
tools/dbt.py."""

import math
import sys
import time
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

import bala_try  # noqa: E402

COLS = ("t_ms,mode,fault,lean_cdeg,rate_cdps,pos_mm,vel_mmps,u_l,u_r,c_l,c_r,gain_pct,trim_user_cdeg,"
        "trim_learned_cdeg,cmd_speed,cmd_turn,src,dt_us")


def recording(seconds=15.0, amp=2.0, grow=1.0, hz=1.8, sat_at=None, drift=0, late=0.0, end=True,
              fall=False, settings=None, arming=1.0):
    """A recording as `bala` writes it: header lines, arming rows, `seconds` of RUN, an optional fall."""
    lines = ["# bala run 0000 part 0", "# conf"]
    for k, v in (settings or {}).items():
        lines.append("# %s = %s" % (k, v))
    lines.append(COLS)
    t = 1000
    rows = 0
    for _ in range(int(arming * 100)):
        lines.append("%d,ARMING,0,0,0,0,0,0,0,0,0,100,0,0,0,0,0,10000" % t)
        t += 10
        rows += 1
    n = int(seconds * 100)
    for i in range(n):
        x = i / 100.0
        a = amp * (grow ** (x / seconds))
        lean = int(a * 100 * math.sin(2 * math.pi * hz * x))
        c = 400 if sat_at is None else (1000 if abs(lean) >= sat_at * 100 else 300)
        dt = 10000 if (late == 0 or i % int(1 / late)) else 30000
        pos = int(drift * i / n)
        lines.append("%d,RUN,0,%d,0,%d,0,%d,%d,%d,%d,100,0,0,0,0,0,%d" % (t, lean, pos, c, c, c, c, dt))
        t += 10
        rows += 1
    if fall:
        lines.append("%d,FALLEN,0,4500,0,0,0,0,0,0,0,100,0,0,0,0,0,10000" % t)
        rows += 1
    if end:
        lines.append("# end rows=%d drops=0" % rows)
    return "\n".join(lines) + "\n"


def segments(parts, settings=None, run=3, footer=None):
    """A recording from a list of (mode, seconds, amplitude_deg): the rows `bala` writes at 100 Hz."""
    lines = ["# bala run %04d part 0" % run, "# conf"]
    for k, v in (settings or {}).items():
        lines.append("# %s = %s" % (k, v))
    lines += ["# rate_hz 100", COLS]
    t = 1000
    for mode, seconds, amp in parts:
        fault = 1 if mode == "FAULT" else 0
        name = "FALLEN" if mode == "FAULT" else mode
        for i in range(int(seconds * 100)):
            lean = int(amp * 100 * math.sin(2 * math.pi * 1.8 * i / 100.0)) if mode == "RUN" else (4500 if name == "FALLEN" else 0)
            c = 400 if mode == "RUN" else 0
            lines.append("%d,%s,%d,%d,0,%d,0,%d,%d,%d,%d,100,0,0,0,0,0,10000" % (t, name, fault, lean, i if mode == "RUN" else 0, c, c, c, c))
            t += 10
    if footer:
        lines.append(footer)
    return "\n".join(lines) + "\n"


def read(text):
    return bala_try.analyse(bala_try.parse(text))


def test_a_steady_swing_has_its_amplitude_and_frequency():
    out = read(recording(amp=3.0, hz=1.8))
    assert out["swing_deg"] == pytest.approx(3.0, rel=0.1)
    assert out["freq_hz"] == pytest.approx(1.8, rel=0.1)
    assert out["trend"] == "steady"
    assert out["upright_s"] == pytest.approx(15.0, abs=0.1)


def test_growing_and_shrinking_are_told_apart():
    assert read(recording(amp=1.0, grow=6.0))["trend"] == "growing"
    assert read(recording(amp=6.0, grow=0.15))["trend"] == "shrinking"


def test_the_share_of_saturated_commands_drift_and_lateness():
    out = read(recording(amp=3.0, sat_at=1.5, drift=-400, late=0.1))
    assert 0.3 < out["sat_share"] < 0.9
    assert out["drift_mm"] == pytest.approx(-400, abs=5)
    assert out["drift_mmps"] == pytest.approx(-400 / 15.0, abs=1)
    assert out["late_share"] == pytest.approx(0.1, abs=0.02)
    assert out["dt_max_ms"] == pytest.approx(30.0)
    assert read(recording())["late_share"] == 0


def test_the_recording_state_is_closed_synced_at_the_fall_or_cut_short():
    assert read(recording(end=True))["recording"] == "closed"
    assert read(recording(end=False, fall=True))["recording"] == "synced at the fall"
    assert read(recording(end=False))["recording"] == "cut short"
    assert "CUT SHORT" in bala_try.report(read(recording(end=False)))


def test_a_run_that_fell_says_when_and_how_long_it_held():
    out = read(recording(seconds=2.5, amp=8.0, grow=3.0, fall=True, end=False))
    assert out["upright_s"] == pytest.approx(2.5, abs=0.1)
    assert out["ended_by"].startswith("fall")


def test_the_time_limit_is_named_as_the_end():
    out = read(recording(seconds=15.0, settings={"max_run_s": 15}))
    assert out["ended_by"] == "time limit"


def test_a_file_with_no_balancing_is_said_so():
    out = read(recording(seconds=0.1))
    assert out["verdict"] == "no balancing rows"
    assert "no balancing rows" in bala_try.report(out)


def test_the_header_settings_are_shown():
    text = bala_try.report(read(recording(settings={"k_rate": "28.3", "gain": "100", "dz_factor": "0.000"})))
    assert "k_rate=28.3" in text and "dz_factor=0" in text


def test_a_fast_vibration_is_measured_and_a_slow_swing_is_not():
    t = [i / 100.0 for i in range(600)]
    slow = [100 * math.sin(2 * math.pi * 1.5 * x) for x in t]
    fast = [v + (80 * math.sin(2 * math.pi * 17 * x) if 3 <= x < 4 else 0) for v, x in zip(slow, t)]
    assert bala_try._buzz(t, slow)[0] < 12
    rms, at = bala_try._buzz(t, fast)
    assert rms == pytest.approx(80 / 2 ** 0.5, rel=0.2)
    assert 2.9 <= at <= 3.6


def test_a_15_second_recording_is_read_in_well_under_five_seconds(tmp_path):
    f = tmp_path / "r.csv"
    f.write_text(recording(seconds=15.0, amp=3.0))
    t0 = time.perf_counter()
    bala_try.main([str(f)])
    assert time.perf_counter() - t0 < 1.0


class FakeBoard:
    """The serial shell of one session over files held as text: `ls`, `grep`, `sed -n s///p` and `tail -n` as the
    board's own tools answer them (the small regular expression of its grep: classes, digits, ^). It counts the bytes
    it hands back."""

    def __init__(self, files):
        self.files = files
        self.calls = []
        self.sent = 0

    def _one(self, cmd):
        import re
        cmd = cmd.strip()
        if cmd == "ls /sd/bala":
            return "\r\n".join(sorted(self.files)) + "\r\n"
        m = re.fullmatch(r'grep "(.*)" /sd/bala/(\S+)', cmd)
        if m:
            return "".join(l + "\n" for l in self.files[m.group(2)].splitlines() if re.search(m.group(1), l))
        m = re.fullmatch(r'sed -n "s/(.*)/R/p" /sd/bala/(\S+)', cmd)
        if m:
            pat = m.group(1)
            return "".join(re.sub(pat, "R", l) + "\n" for l in self.files[m.group(2)].splitlines() if re.search(pat, l))
        m = re.fullmatch(r"tail -n (\d+) /sd/bala/(\S+)", cmd)
        if m:
            return "".join(l + "\n" for l in self.files[m.group(2)].splitlines()[-int(m.group(1)):])
        raise AssertionError("the board's shell cannot run: %r" % cmd)

    def __call__(self, command, timeout):
        self.calls.append(command)
        assert len(command) < 255
        out = "".join(self._one(c) for c in command.split(";")) if not command.startswith("sed") else self._one(command)
        self.sent += len(out)
        return out


class _A:
    run = None
    rows = 400


def board_read(text, **kw):
    board = FakeBoard({"0003-0.csv": text, "readme.txt": ""})
    a = _A()
    for k, v in kw.items():
        setattr(a, k, v)
    got, times = bala_try.read_board(a, runner=board)
    return bala_try.parse(got, times), board


def test_the_board_read_is_one_session_and_reads_the_newest_run():
    board = FakeBoard({"0003-0.csv": recording(seconds=2.0), "0007-0.csv": recording(seconds=2.0),
                       "0007-1.csv": recording(seconds=2.0), "readme.txt": ""})
    bala_try.read_board(_A(), runner=board)
    assert board.calls[0] == "ls /sd/bala"
    assert all("0003" not in c for c in board.calls)
    assert all("/sd/bala/0007-" in c for c in board.calls[1:])
    assert any("tail -n 2 /sd/bala/0007-1.csv" in c for c in board.calls)
    b = FakeBoard({"0003-0.csv": recording(seconds=2.0), "0007-0.csv": recording(seconds=2.0)})
    a = _A()
    a.run = 3
    bala_try.read_board(a, runner=b)
    assert all("0007" not in c for c in b.calls)


def test_what_the_board_read_returns_is_what_the_analysis_needs():
    full = recording(seconds=15.0, amp=3.0, hz=1.8, settings={"k_rate": "14.15"})
    rec, board = board_read(full)
    part, whole = bala_try.analyse(rec), read(full)
    assert part["recording"] == "closed" and part["settings"]["k_rate"] == 14.15
    assert part["upright_s"] == pytest.approx(whole["upright_s"], abs=0.02)
    assert part["swing_deg"] == pytest.approx(whole["swing_deg"], rel=0.05)
    assert part["trend"] == whole["trend"]
    assert part["freq_hz"] == pytest.approx(whole["freq_hz"], rel=0.05)
    assert part["drift_mm"] == whole["drift_mm"]
    assert board.sent < 0.45 * len(full)


def test_an_early_fall_followed_by_a_long_wait_is_read_from_the_balancing_rows():
    text = segments([("ARMING", 1.0, 0), ("RUN", 3.0, 6.0), ("FALLEN", 40.0, 0)])
    rec, board = board_read(text)
    out = bala_try.analyse(rec)
    assert out["upright_s"] == pytest.approx(3.0, abs=0.05)
    assert out["ended_by"].startswith("fall")
    assert out["swing_deg"] == pytest.approx(6.0, rel=0.15)
    assert out["recording"] == "synced at the fall"
    assert board.sent < 0.2 * len(text)
    assert read(text)["swing_deg"] == pytest.approx(out["swing_deg"], rel=0.05)


def test_each_arming_is_timed_apart():
    text = segments([("ARMING", 1.0, 0), ("RUN", 4.0, 3.0), ("FAULT", 3.0, 0), ("IDLE", 2.0, 0), ("ARMING", 1.0, 0),
                     ("RUN", 6.0, 3.0), ("IDLE", 1.0, 0)], settings={"max_run_s": 10}, footer="# end rows=1 drops=0")
    for out in (read(text), bala_try.analyse(board_read(text)[0])):
        assert out["armings_s"] == [pytest.approx(3.99, abs=0.03), pytest.approx(5.99, abs=0.03)]
        assert out["on_s"] == pytest.approx(10.0, abs=0.1)
        assert out["upright_s"] == pytest.approx(6.0, abs=0.05)
        assert out["ended_by"] == "time limit"
    assert "armings:    2:" in bala_try.report(read(text))


def test_a_balancing_run_that_ends_by_a_fall_says_so_after_two_armings():
    text = segments([("ARMING", 1.0, 0), ("RUN", 2.0, 3.0), ("IDLE", 1.0, 0), ("ARMING", 1.0, 0), ("RUN", 5.0, 3.0),
                     ("FALLEN", 3.0, 0)])
    assert read(text)["ended_by"].startswith("fall")
    assert len(read(text)["armings_s"]) == 2


def test_the_balancing_rows_of_a_window_are_named_by_a_few_patterns_of_the_boards_grep():
    import re
    for lo, hi in [(0, 5), (7, 7), (99, 100), (123, 4567), (20300, 20999), (998, 1203), (987654, 1000100)]:
        pats = [re.compile("^" + p + "$") for p in bala_try.digit_ranges(str(lo), str(hi))]
        probes = list(range(max(0, lo - 3), min(hi + 4, lo + 6000))) + [hi - 1, hi, hi + 1, hi + 2]
        for v in probes:
            assert any(p.match(str(v)) for p in pats) == (lo <= v <= hi), (lo, hi, v)
    assert len(bala_try.digit_ranges("12300", "16699")) <= 8


def test_the_board_read_says_so_when_the_card_has_nothing():
    with pytest.raises(SystemExit):
        bala_try.read_board(_A(), runner=FakeBoard({"readme.txt": ""}))


def test_a_rejected_key_or_a_refused_file_is_said():
    text = recording().replace(COLS, "# conf_note rejected: k_rate\n" + COLS)
    assert "bala.conf:  rejected: k_rate" in bala_try.report(read(text))


def test_an_older_run_than_the_last_read_is_refused(tmp_path, capsys):
    f = tmp_path / "r.csv"
    f.write_text(recording().replace("run 0000", "run 0007"))
    bala_try.main([str(f), "--after", "6"])
    assert capsys.readouterr().out.startswith("run 0007\n")
    with pytest.raises(SystemExit) as e:
        bala_try.main([str(f), "--after", "7"])
    assert e.value.code == 3
    assert "NO NEW RUN" in capsys.readouterr().out


def test_after_refuses_a_file_without_a_run_number(tmp_path, capsys):
    f = tmp_path / "r.csv"
    f.write_text(recording().replace("# bala run 0000 part 0\n", ""))
    with pytest.raises(SystemExit) as e:
        bala_try.main([str(f), "--after", "3"])
    assert e.value.code == 3
    assert "NO RUN NUMBER" in capsys.readouterr().out
