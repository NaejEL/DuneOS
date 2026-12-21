"""`dbt bala pull` and `dbt bala analyse` over a fake shell and recordings of known truth."""
import contextlib
import math
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import bala_data, cli  # noqa: E402

GOLDEN = REPO_ROOT / "tests" / "host" / "data" / "bala_run_sample.csv"
COLUMNS = ",".join(bala_data.COLUMNS)


def golden_text() -> str:
    return GOLDEN.read_text(encoding="utf-8")


class FakeShell:
    def __init__(self, files):
        self.files = files
        self.cats = []

    def run(self, command, timeout=0):
        if command == "ls /sd/bala":
            return "\n".join(sorted(self.files)) + "\n", 0
        if command.startswith("cat /sd/bala/"):
            name = command.rsplit("/", 1)[1]
            self.cats.append(name)
            if name in self.files:
                return self.files[name], 0
            return "cat: no such file\n", 1
        return "", 1


@pytest.fixture
def shell(monkeypatch):
    holder = {}

    def install(files):
        holder["sh"] = FakeShell(files)

        @contextlib.contextmanager
        def opener(args):
            yield holder["sh"]

        monkeypatch.setattr(bala_data, "open_transport", opener)
        return holder["sh"]

    return install


def run_cli(*argv) -> int:
    with pytest.raises(SystemExit) as exc:
        cli.main(list(argv))
    return exc.value.code


def test_golden_file_parses_and_is_whole():
    rec = bala_data.parse_text(golden_text())
    assert [r["t_ms"] for r in rec.rows] == [0, 10, 20, 30]
    assert rec.rows[0]["mode"] == "ARMING" and rec.rows[3]["fault"] == 3
    assert rec.footer_rows == 4 and rec.footer_drops == 0
    assert rec.header["rate_hz"] == "100" and rec.header["build"] == "test0001"
    assert bala_data.verdict(rec) is None


def test_pull_fetches_a_whole_file_and_checks_its_footer(shell, tmp_path):
    shell({"0000-0.csv": golden_text()})
    out = tmp_path / "runs"
    assert run_cli("bala", "pull", "--out", str(out)) == 0
    assert (out / "0000-0.csv").read_text(encoding="utf-8") == golden_text()


def test_pull_reports_a_file_cut_before_its_footer(shell, tmp_path, capsys):
    cut = golden_text().rsplit("# end", 1)[0]
    shell({"0000-0.csv": cut})
    assert run_cli("bala", "pull", "--out", str(tmp_path / "r")) == 1
    assert "truncated" in capsys.readouterr().out


def test_pull_reports_a_footer_that_counts_more_rows_than_the_file_holds(shell, tmp_path, capsys):
    lines = golden_text().splitlines()
    del lines[-3]
    shell({"0000-0.csv": "\n".join(lines) + "\n"})
    assert run_cli("bala", "pull", "--out", str(tmp_path / "r")) == 1
    assert "footer says 4 rows" in capsys.readouterr().out


def test_pull_accepts_a_split_pair(shell, tmp_path):
    first = golden_text().replace("# end rows=4 drops=0", "# cont")
    second = golden_text().replace("part 0", "part 1")
    sh = shell({"0000-0.csv": first, "0000-1.csv": second})
    out = tmp_path / "r"
    assert run_cli("bala", "pull", "--out", str(out)) == 0
    assert sorted(p.name for p in out.iterdir()) == ["0000-0.csv", "0000-1.csv"]
    assert sh.cats == ["0000-0.csv", "0000-1.csv"]


def test_pull_skips_what_it_already_has_whole_and_refetches_the_rest(shell, tmp_path):
    out = tmp_path / "r"
    out.mkdir()
    (out / "0000-0.csv").write_text(golden_text(), encoding="utf-8")
    (out / "0001-0.csv").write_text(golden_text().rsplit("# end", 1)[0], encoding="utf-8")
    sh = shell({"0000-0.csv": golden_text(), "0001-0.csv": golden_text()})
    assert run_cli("bala", "pull", "--out", str(out)) == 0
    assert sh.cats == ["0001-0.csv"]


def test_pull_from_a_card_mounted_on_the_pc(tmp_path, capsys):
    card = tmp_path / "card" / "bala"
    card.mkdir(parents=True)
    (card / "0003-0.csv").write_text(golden_text(), encoding="utf-8")
    (card / "0003-1.csv").write_text(golden_text().rsplit("# end", 1)[0], encoding="utf-8")
    out = tmp_path / "out"
    assert run_cli("bala", "pull", "--from", str(tmp_path / "card"), "--out", str(out)) == 1
    assert (out / "0003-0.csv").exists()
    assert "0003-1.csv: truncated" in capsys.readouterr().out


# --- analyse, on recordings whose truth is known -------------------------------------------

def make_row(i, mode="RUN", lean=0.0, rate=0, vel=0, c=0, cmd=0, dt=10000, gain=100):
    return (f"{i * 10},{mode},0,{round(lean * 100)},{rate},0,{vel},{c},{c},{c},{c},{gain},0,0,"
            f"{cmd},0,0,{dt}")


def write_recording(path, rows, rate_hz=100):
    text = f"# bala run 0000 part 0\n# rate_hz {rate_hz}\n{COLUMNS}\n" + "\n".join(rows)
    text += f"\n# end rows={len(rows)} drops=0\n"
    path.write_text(text, encoding="utf-8")
    return path


def analyse_file(path):
    return bala_data.analyse(bala_data.parse_file(path))["whole"]


def test_a_growing_oscillation_gives_its_frequency_and_growth(tmp_path):
    rows = []
    for i in range(240):
        t = i * 0.01
        rows.append(make_row(i, lean=1.0 * 1.2 ** (2.5 * t) * math.sin(2 * math.pi * 2.5 * t)))
    m = analyse_file(write_recording(tmp_path / "osc.csv", rows))
    assert m["freq_hz"] == pytest.approx(2.5, abs=0.1)
    assert m["growth"] == pytest.approx(1.2, abs=0.05)


def test_an_offset_gives_the_balance_lean(tmp_path):
    rows = [make_row(i, lean=8.0 + 0.2 * math.sin(i)) for i in range(300)]
    rows += [make_row(300 + i, lean=20.0, vel=500) for i in range(50)]
    m = analyse_file(write_recording(tmp_path / "off.csv", rows))
    assert m["balance_lean_deg"] == pytest.approx(8.0, abs=0.3)


def test_the_saturation_share(tmp_path):
    rows = [make_row(i, c=1000 if i % 10 < 3 else 200) for i in range(1000)]
    m = analyse_file(write_recording(tmp_path / "sat.csv", rows))
    assert m["saturation"] == pytest.approx(0.30, abs=0.01)


def test_the_loop_jitter_percentiles_and_overruns(tmp_path):
    dts = [10000] * 90 + [12000] * 9 + [20000]
    rows = [make_row(i, dt=d) for i, d in enumerate(dts)]
    dt = analyse_file(write_recording(tmp_path / "dt.csv", rows))["dt"]
    assert (dt["p50"], dt["p99"], dt["max"], dt["overruns"]) == (10000, 12000, 20000, 1)


def test_the_delay_from_the_correlation_lag(tmp_path):
    period = 0.01
    lag = 2
    cmd = [math.sin(2 * math.pi * 1.3 * i * period) + 0.7 * math.sin(2 * math.pi * 3.7 * i * period)
           + 0.4 * math.sin(2 * math.pi * 7.1 * i * period) for i in range(600)]
    rate, rows = 0.0, []
    for i in range(600):
        rows.append(make_row(i, rate=round(rate * 100), c=round(cmd[i] * 1000)))
        past = cmd[i - lag] if i >= lag else 0.0
        rate += 200.0 * past * period
    m = analyse_file(write_recording(tmp_path / "lag.csv", rows))
    assert m["delay_s"] == pytest.approx(0.020, abs=0.010)


def test_segments_are_separated_by_the_modes_between_them(tmp_path):
    rows = [make_row(i, mode="RUN") for i in range(50)] + [make_row(50 + i, mode="FALLEN") for i in range(20)]
    rows += [make_row(70 + i, mode="RUN") for i in range(50)]
    rec = bala_data.parse_file(write_recording(tmp_path / "seg.csv", rows))
    result = bala_data.analyse(rec)
    assert len(result["segments"]) == 2 and result["starts_ms"] == [0, 700]
    assert result["whole"]["run_rows"] == 100


def test_the_cli_prints_the_metrics_and_writes_the_png_at_the_requested_size(tmp_path, capsys):
    from PIL import Image
    rows = [make_row(i, lean=2.0 * math.sin(i / 8.0), c=int(300 * math.sin(i / 8.0))) for i in range(200)]
    rec = write_recording(tmp_path / "plot.csv", rows)
    png = tmp_path / "plot.png"
    cli.main(["bala", "analyse", str(rec), "--png", str(png), "--width", "640", "--height", "320"])
    out = capsys.readouterr().out
    assert "RUN segment 1" in out and "whole run" in out and "oscillation" in out
    with Image.open(png) as img:
        img.load()
        assert img.size == (640, 320)


def test_analyse_takes_a_directory_of_parts(tmp_path):
    first = golden_text().replace("# end rows=4 drops=0", "# cont")
    (tmp_path / "0000-0.csv").write_text(first, encoding="utf-8")
    (tmp_path / "0000-1.csv").write_text(golden_text(), encoding="utf-8")
    rec = bala_data.load_recordings(tmp_path)
    assert len(rec.rows) == 8


class FakeLive:
    def __init__(self, lines):
        self.lines = lines
        self.command = None

    def stream(self, command, on_line, stop):
        self.command = command
        for line in self.lines:
            on_line(line)
        assert stop()


def live_lines(rows, gap_after=None, gap=0):
    row = "{t},RUN,0,10,0,0,0,100,100,120,120,100,0,0,0,0,0,10000"
    out = ["__noise__", "# bala run 0000 part 0", f"# conf", COLUMNS]
    for i in range(rows):
        out.append(row.format(t=i * 10))
        if gap_after == i:
            out.append(f"# gap {gap}")
    return out


def test_listen_writes_a_recording_the_analyser_reads_and_counts_the_gaps(tmp_path):
    node = FakeLive(live_lines(120, gap_after=40, gap=7) + ["cut,row"])
    shown = []
    path = bala_data.listen(node, tmp_path, lambda: True, say=shown.append)
    assert node.command == "cat /dev/livepipe"
    rec = bala_data.parse_file(path)
    assert len(rec.rows) == 120
    assert rec.footer_rows == 120 and rec.footer_drops == 7
    assert bala_data.verdict(rec) is None
    assert any("lean 0.10 deg" in line for line in shown)
    assert "__noise__" not in path.read_text()
    assert bala_data.analyse(rec)["whole"]


def test_listen_takes_the_next_free_file_and_still_closes_the_file_on_ctrl_c(tmp_path):
    class Interrupted(FakeLive):
        def stream(self, command, on_line, stop):
            for line in self.lines:
                on_line(line)
            raise KeyboardInterrupt

    (tmp_path / "live-0000.csv").write_text("x")
    with pytest.raises(KeyboardInterrupt):
        bala_data.listen(Interrupted(live_lines(5)), tmp_path, lambda: False, say=lambda s: None)
    assert bala_data.parse_file(tmp_path / "live-0001.csv").footer_rows == 5


def test_the_listen_command_is_registered_and_streams_through_the_shell(tmp_path, monkeypatch):
    import contextlib as cl
    node = FakeLive(live_lines(3))

    @cl.contextmanager
    def opener(args):
        yield node

    monkeypatch.setattr(bala_data, "open_transport", opener)
    real = bala_data.listen
    monkeypatch.setattr(bala_data, "listen", lambda t, d, stop, say=print: real(t, d, lambda: True, say))
    assert run_cli("bala", "listen", "--out", str(tmp_path)) == 0
    assert (tmp_path / "live-0000.csv").exists()
