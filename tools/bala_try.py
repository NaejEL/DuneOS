#!/usr/bin/env python3
"""Read one `bala` recording and say how the try went.

    python3 tools/bala_try.py RECORDING.csv          # a file already on the PC
    python3 tools/bala_try.py --usb 3-2              # the newest run on the board's card
    python3 tools/bala_try.py --usb 3-2 --run 7      # run 0007

The board is read over its serial shell in one session: opening the port resets the board, so run this
between two tries, never during one.
"""

import argparse
import os
import re
import sys
import types
from pathlib import Path

RUN_FILE = re.compile(r"^(\d{4})-(\d+)\.csv$")
SAT = 1000
LATE_FACTOR = 1.5
GROW_RATIO = 1.25
SHRINK_RATIO = 0.8
WINDOW_S = 4.0

class Recording:
    def __init__(self):
        self.settings = {}
        self.run = None
        self.rows = []
        self.end = None
        self.complete = False
        self.cut_part = False
        self.K = None
        self.note = ""
        self.rate_hz = 100.0
        self.run_t = None


def parse(text, run_t=None):
    """`run_t`: the t_ms of every balancing row, when the rows themselves were not all read."""
    rec = Recording()
    rec.run_t = sorted(set(run_t)) if run_t else None
    cols = None
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith("#"):
            body = line[1:].strip()
            m = re.match(r"^bala run (\d+) part", body)
            if m and rec.run is None:
                rec.run = int(m.group(1))
            if body.startswith("end"):
                rec.end = body
                rec.complete = True
            m = re.match(r"^K ((?:-?[0-9.]+ ?){5})$", body)
            if m and rec.K is None:
                rec.K = [float(v) for v in m.group(1).split()]
            m = re.match(r"^conf_note (.+)$", body)
            if m:
                rec.note = m.group(1).strip()
            m = re.match(r"^rate_hz (\d+)$", body)
            if m:
                rec.rate_hz = float(m.group(1))
            m = re.match(r"^([a-z_0-9]+) = (-?[0-9.]+)$", body)
            if m and m.group(1) not in rec.settings:
                rec.settings[m.group(1)] = float(m.group(2))
            continue
        if line.startswith("t_ms,"):
            cols = line.split(",")
            continue
        if cols is None:
            continue
        f = line.split(",")
        if len(f) != len(cols):
            continue
        try:
            row = {c: (v if c == "mode" else int(v)) for c, v in zip(cols, f)}
        except ValueError:
            continue
        rec.rows.append(row)
    seen = {}
    for row in rec.rows:
        seen.setdefault(row["t_ms"], row)
    rec.rows = [seen[t] for t in sorted(seen)]
    return rec


def _pk(values):
    return (max(values) - min(values)) / 2.0 if values else 0.0


def _buzz(t, rate, n=6, half_s=50):
    """(rms, when) of the worst half second of the lean rate less its mean over 60 ms."""
    fast = [rate[i] - sum(rate[i - n // 2:i + n // 2]) / n for i in range(n // 2, len(rate) - n // 2)]
    best = (0.0, 0.0)
    for i in range(0, max(1, len(fast) - half_s), half_s // 5):
        part = fast[i:i + half_s]
        best = max(best, ((sum(v * v for v in part) / len(part)) ** 0.5, t[i + n // 2]))
    return best


def _crossings(t, y):
    mean = sum(y) / len(y)
    pts = []
    prev = y[0] - mean
    for i in range(1, len(y)):
        cur = y[i] - mean
        if prev < 0 <= cur:
            frac = -prev / (cur - prev) if cur != prev else 0.0
            pts.append(t[i - 1] + frac * (t[i] - t[i - 1]))
        prev = cur
    return pts


def armings_of(times, rate_hz=100.0):
    """[(start_ms, end_ms)] of the stretches of balancing rows, split where the rows stop for more than a few periods."""
    gap = max(60.0, 4000.0 / rate_hz)
    out = []
    for t in times:
        if out and t - out[-1][1] <= gap:
            out[-1][1] = t
        else:
            out.append([t, t])
    return [(a, b) for a, b in out]


def analyse(rec):
    times = rec.run_t or [r["t_ms"] for r in rec.rows if r["mode"] == "RUN"]
    arms = armings_of(times, rec.rate_hz)
    out = {"rows": len(rec.rows), "complete": rec.complete, "settings": rec.settings,
           "drops": _drops(rec), "note": rec.note, "K": rec.K,
           "armings_s": [(b - a) / 1000.0 for a, b in arms]}
    out["on_s"] = sum(out["armings_s"])
    if rec.complete:
        out["recording"] = "closed"
    elif rec.rows and rec.rows[-1]["mode"] == "FALLEN":
        out["recording"] = "synced at the fall"
    else:
        out["recording"] = "cut short"
    if not arms:
        out["run_rows"] = 0
        out["upright_s"] = 0.0
        out["verdict"] = "no balancing rows"
        return out
    t0, t1 = arms[-1]
    run = [r for r in rec.rows if r["mode"] == "RUN" and t0 <= r["t_ms"] <= t1]
    out["run_rows"] = len(run)
    out["upright_s"] = (t1 - t0) / 1000.0
    if len(run) < 20:
        out["verdict"] = "no balancing rows"
        return out
    out["ended_by"] = _ended_by(rec, t1, out["on_s"])
    t = [(r["t_ms"] - t0) / 1000.0 for r in run]
    lean = [r["lean_cdeg"] for r in run]

    w0 = max(0.0, t[-1] - WINDOW_S)
    idx = [i for i, x in enumerate(t) if x >= w0]
    win_t = [t[i] for i in idx]
    win_y = [lean[i] for i in idx]
    out["swing_deg"] = _pk(win_y) / 100.0
    cr = _crossings(win_t, win_y) if len(win_y) > 3 else []
    out["freq_hz"] = (len(cr) - 1) / (cr[-1] - cr[0]) if len(cr) >= 3 and cr[-1] > cr[0] else 0.0

    half = len(win_y) // 2
    a1, a2 = _pk(win_y[:half]), _pk(win_y[half:])
    out["trend"] = "too short"
    if len(win_y) >= 100 and a1 > 0:
        ratio = a2 / a1
        out["trend_ratio"] = ratio
        out["trend"] = ("growing" if ratio >= GROW_RATIO else
                        "shrinking" if ratio <= SHRINK_RATIO else "steady")

    sat = sum(1 for r in run if max(abs(r["c_l"]), abs(r["c_r"])) >= SAT)
    out["sat_share"] = sat / len(run)
    out["drift_mm"] = run[-1]["pos_mm"] - run[0]["pos_mm"]
    out["drift_mmps"] = out["drift_mm"] / out["upright_s"] if out["upright_s"] > 0 else 0.0

    dts = sorted(r["dt_us"] for r in run)
    med = dts[len(dts) // 2]
    out["dt_median_us"] = med
    out["dt_max_ms"] = dts[-1] / 1000.0
    out["late_share"] = sum(1 for d in dts if d > LATE_FACTOR * med) / len(dts)
    out["buzz_dps"], out["buzz_at_s"] = _buzz(t, [r["rate_cdps"] / 100.0 for r in run])
    return out


def _drops(rec):
    m = re.search(r"drops=(\d+)", rec.end or "")
    return int(m.group(1)) if m else None


def _ended_by(rec, end_t, on_s):
    lim = rec.settings.get("max_run_s", 0.0)
    if lim and on_s >= lim - 0.5:
        return "time limit"
    after = [r for r in rec.rows if r["t_ms"] > end_t]
    if not after:
        return "recording ended while balancing"
    row = after[0]
    if row["fault"]:
        return "fault %d" % row["fault"]
    if row["mode"] in ("IDLE", "CALIB"):
        return "motors turned off (%s)" % row["mode"]
    return "fall (%s)" % row["mode"]


def _fmt(v):
    return ("%.1f" % v).rstrip("0").rstrip(".")


def report(out):
    lines = []
    s = out["settings"]
    shown = [k for k in ("gain", "k_pos", "k_vel", "k_lean", "k_rate", "k_prev", "dz_factor",
                         "max_run_s") if k in s]
    if shown:
        lines.append("settings:   " + "  ".join("%s=%s" % (k, _fmt(s[k])) for k in shown))
    lines.append("recording:  %s%s" % (
        {"closed": "closed (# end)",
         "synced at the fall": "ends at the fall, rows on the card, no # end (the app was still up)",
         "cut short": "CUT SHORT: no # end and no fall at the end, the last second or more is missing"
         }[out["recording"]],
        "" if out.get("drops") in (None, 0) else ", %d samples dropped" % out["drops"]))
    if out.get("note"):
        lines.append("bala.conf:  %s" % out["note"])
    if out["run_rows"] < 20:
        lines.append("upright:    no balancing rows")
        return "\n".join(lines)
    if len(out["armings_s"]) > 1:
        lines.append("armings:    %d: %s; %.2f s balancing in all" % (
            len(out["armings_s"]), ", ".join("%.2f s" % v for v in out["armings_s"]), out["on_s"]))
    lines.append("upright:    %.2f s%s, ended by %s" % (
        out["upright_s"], " (the last arming)" if len(out["armings_s"]) > 1 else "", out["ended_by"]))
    lines.append("swing:      %.1f deg, %.2f Hz over the last %.0f s, %s%s" % (
        out["swing_deg"], out["freq_hz"], WINDOW_S, out["trend"],
        "" if "trend_ratio" not in out else " (x%.2f)" % out["trend_ratio"]))
    lines.append("vibration:  %.0f deg/s rms above 10 Hz in the worst half second, at %.1f s" % (
        out["buzz_dps"], out["buzz_at_s"]))
    lines.append("saturated:  %.0f%% of the periods read" % (100 * out["sat_share"]))
    lines.append("drift:      %d mm (%.0f mm/s)" % (out["drift_mm"], out["drift_mmps"]))
    lines.append("lateness:   %.1f%% of the periods read late, median %.2f ms, worst %.1f ms" % (
        100 * out["late_share"], out["dt_median_us"] / 1000.0, out["dt_max_ms"]))
    return "\n".join(lines)


TAIL_ROWS = 400


class _Board:
    """One serial session for the whole read: opening the port resets the board, so it happens once."""

    def __init__(self, args):
        tools = str(Path(__file__).resolve().parent)
        if tools not in sys.path:
            sys.path.insert(0, tools)
        try:
            from dbt import shell
        except ImportError:
            venv = Path(tools) / ".dbt-venv" / "bin" / "python"
            if venv.exists() and Path(sys.executable).resolve() != venv.resolve():
                os.execv(str(venv), [str(venv), __file__] + sys.argv[1:])
            raise SystemExit("the serial read needs dbt's packages: run it with tools/.dbt-venv/bin/python")
        self.shell = shell
        ns = types.SimpleNamespace(port=args.port, usb=args.usb, prompt_timeout=shell.DEFAULT_PROMPT_S)
        self.session = shell._session(ns, shell.make_seams())

    def __enter__(self):
        self.session.__enter__()
        try:
            self.session.open()
        except self.shell.ShellError as exc:
            raise SystemExit(str(exc))
        return self

    def __exit__(self, *exc):
        return self.session.__exit__(*exc)

    def __call__(self, command, timeout):
        try:
            res = self.session.run(command, timeout)
        except self.shell.ShellError as exc:
            raise SystemExit(str(exc))
        if res.outcome != "ok":
            raise SystemExit("`%s` did not finish (%s)" % (command, res.outcome))
        return res.output


def digit_ranges(lo, hi):
    """Patterns of the small regular expression of the board's `grep` ([0-9], [3-7], digits) that match exactly the
    integers lo..hi written in decimal, a few of them."""
    def cls(a, b):
        return a if a == b else "[%s-%s]" % (a, b)

    def rng(lo, hi):
        n = len(lo)
        if n == 1:
            return [cls(lo, hi)]
        if lo == "0" * n and hi == "9" * n:
            return ["[0-9]" * n]
        if lo[0] == hi[0]:
            return [lo[0] + p for p in rng(lo[1:], hi[1:])]
        out = [lo[0] + p for p in rng(lo[1:], "9" * (n - 1))]
        if int(lo[0]) + 1 <= int(hi[0]) - 1:
            out.append(cls(str(int(lo[0]) + 1), str(int(hi[0]) - 1)) + "[0-9]" * (n - 1))
        out += [hi[0] + p for p in rng("0" * (n - 1), hi[1:])]
        return out

    out = []
    a, b = int(lo), int(hi)
    while a <= b:
        width = len(str(a))
        top = min(b, 10 ** width - 1)
        out += rng(str(a), str(top))
        a = top + 1
    return out


def read_board(args, runner=None):
    """(text, times) of the newest run: its header, the t_ms of every balancing row, then the rows of the last
    arming's final `--rows` rows, its first row and the footer. A 15 s run is about 100 KB and the line carries
    11 KB/s; the times are about 7 bytes a row."""
    rows = getattr(args, "rows", TAIL_ROWS)
    if runner is None:
        with _Board(args) as board:
            return read_board(args, board)
    names = RUN_FILE_NAMES(runner("ls /sd/bala", 20))
    if not names:
        raise SystemExit("no recording under /sd/bala")
    runs = sorted({r for r, _ in names})
    run = args.run if args.run is not None else runs[-1]
    parts = sorted(p for r, p in names if r == run)
    if not parts:
        raise SystemExit("run %04d is not on the card" % run)
    path = lambda p: "/sd/bala/%04d-%d.csv" % (run, p)
    text = runner('grep "^#" %s; grep "^t_ms" %s' % (path(parts[0]), path(parts[0])), 60)
    m = re.search(r"# rate_hz (\d+)", text)
    rate = float(m.group(1)) if m else 100.0
    times, where = [], {}
    for p in parts:
        out = runner('sed -n "s/,RUN,.*/R/p" %s' % path(p), 120)
        found = [int(v) for v in re.findall(r"^(\d+)R\s*$", out, re.M)]
        if out.strip() and not found:
            raise SystemExit("the board's sed did not give the balancing times: %s" % out.strip()[:80])
        times += found
        where.update({t: p for t in found})
    if not times:
        return text, []
    start, end = armings_of(sorted(set(times)), rate)[-1]
    lo = max(start, end - int(rows * 1000 / rate))
    last = path(where[end])
    cmds = ['grep "^%d," %s' % (start, last)]
    for pat in digit_ranges(str(lo // 100 * 100), str((end + 300) // 100 * 100 + 99)):   # whole hundreds: a few patterns, not a dozen
        cmds.append('grep "^%s," %s' % (pat, last))
    cmds.append("tail -n 2 %s" % last)
    line = ""
    for c in cmds:
        if line and len(line) + len(c) + 2 > 240:
            text += "\n" + runner(line, 60)
            line = ""
        line = c if not line else line + "; " + c
    if line:
        text += "\n" + runner(line, 60)
    return text, times


def RUN_FILE_NAMES(listing):
    found = []
    for tok in listing.split():
        m = RUN_FILE.match(tok.strip())
        if m:
            found.append((int(m.group(1)), int(m.group(2))))
    return found


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("file", nargs="?", help="a recording CSV on this machine")
    ap.add_argument("--usb")
    ap.add_argument("--port")
    ap.add_argument("--run", type=int)
    ap.add_argument("--rows", type=int, default=TAIL_ROWS,
                    help="rows read from the end of the run on the board (default %d, about 4 s)" % TAIL_ROWS)
    ap.add_argument("--after", type=int, metavar="RUN",
                    help="the newest run you already read: exit 3 when the card has nothing newer")
    args = ap.parse_args(argv)
    times = None
    if args.file:
        text = Path(args.file).read_text(errors="replace")
    elif args.usb or args.port:
        text, times = read_board(args)
    else:
        ap.error("give a file, or --usb / --port")
    rec = parse(text, times)
    head = "run %04d" % rec.run if rec.run is not None else "run ?"
    if args.after is not None and rec.run is None:
        print("NO RUN NUMBER: the file has no `# bala run NNNN` line, so it cannot be told from an older run.")
        sys.exit(3)
    if args.after is not None and rec.run <= args.after:
        print("NO NEW RUN: the newest on the card is %s, not newer than %04d; it is not from this try." % (head, args.after))
        sys.exit(3)
    print(head)
    print(report(analyse(rec)))


if __name__ == "__main__":
    main()
