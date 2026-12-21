"""`dbt bala pull` and `dbt bala analyse`: the run recordings of the balancing app.

bala writes every run to /sd/bala/<run>-<part>.csv as text (apps/user/bala/bala_rec.c): `#` header
lines, one CSV row per control period in fixed point, `# cont` at the end of a part that has a
successor and `# end rows=<n> drops=<n>` at the end of the last one. `pull` fetches the files over
the serial shell (or reads a card mounted on the PC) and checks each against its footer; `analyse`
turns a recording into the numbers that tell how the robot balanced.
"""
import contextlib
import math
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

CARD_DIR = "/sd/bala"
PART_NAME = re.compile(r"\b(\d{4})-(\d+)\.csv\b")
FOOTER = re.compile(r"^# end rows=(\d+) drops=(\d+)$")
COLUMNS = ("t_ms", "mode", "fault", "lean_cdeg", "rate_cdps", "pos_mm", "vel_mmps", "u_l", "u_r",
           "c_l", "c_r", "gain_pct", "trim_user_cdeg", "trim_learned_cdeg", "cmd_speed", "cmd_turn",
           "src", "dt_us")
SATURATED = 999
SMALL_SPEED_MMPS = 50
SMALL_CMD = 50
SWING_MIN_DEG = 0.3
LAG_MAX_S = 0.1
DEFAULT_PNG_SIZE = (1200, 600)


class RecordingError(Exception):
    pass


@dataclass
class Recording:
    header: dict = field(default_factory=dict)
    rows: list = field(default_factory=list)
    footer_rows: int | None = None
    footer_drops: int | None = None
    cont: bool = False

    @property
    def whole(self) -> bool:
        return self.footer_rows is not None and self.footer_rows == len(self.rows)

    @property
    def rate_hz(self) -> int:
        return int(self.header.get("rate_hz", self.header.get("rate", 100)))


def parse_text(text: str) -> Recording:
    rec = Recording()
    names = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#"):
            m = FOOTER.match(line)
            if m:
                rec.footer_rows, rec.footer_drops = int(m.group(1)), int(m.group(2))
            elif line == "# cont":
                rec.cont = True
            else:
                body = line[1:].strip()
                key, _, value = body.partition(" = ") if " = " in body else body.partition(" ")
                rec.header[key.strip()] = value.strip()
            continue
        fields = line.split(",")
        if fields[0] == "t_ms":
            names = fields
            continue
        if names is None:
            raise RecordingError("a data row before the column line")
        if len(fields) != len(names):
            raise RecordingError(f"a row of {len(fields)} fields, the columns are {len(names)}")
        row = dict(zip(names, fields))
        for key in names:
            if key != "mode":
                row[key] = int(row[key])
        rec.rows.append(row)
    return rec


def parse_file(path) -> Recording:
    return parse_text(Path(path).read_text(encoding="utf-8"))


def verdict(rec: Recording) -> str | None:
    """Why a part cannot be trusted, or None when its footer matches what it holds."""
    if rec.footer_rows is None and not rec.cont:
        return "truncated: no '# end' and no '# cont'"
    if rec.footer_rows is not None and rec.footer_rows != len(rec.rows):
        return f"truncated: footer says {rec.footer_rows} rows, the file holds {len(rec.rows)}"
    return None


# --- pull ------------------------------------------------------------------------------

def list_parts(transport) -> list[str]:
    out, status = transport.run(f"ls {CARD_DIR}")
    if status not in (0, None):
        raise RecordingError(f"`ls {CARD_DIR}` failed ({status}): {out.strip()}")
    names = sorted({m.group(0) for m in PART_NAME.finditer(out)})
    return names


def pull(transport, dest: Path, say=print) -> int:
    """Fetches every part into `dest`; returns the number of parts that are not whole."""
    dest.mkdir(parents=True, exist_ok=True)
    bad = 0
    for name in list_parts(transport):
        target = dest / name
        if target.exists():
            with contextlib.suppress(RecordingError):
                if verdict(parse_file(target)) is None:
                    say(f"{name}: already fetched")
                    continue
        out, status = transport.run(f"cat {CARD_DIR}/{name}")
        if status not in (0, None):
            say(f"{name}: cat failed ({status})")
            bad += 1
            continue
        target.write_text(out, encoding="utf-8")
        bad += _report(name, target, say)
    return bad


def pull_from(src: Path, dest: Path, say=print) -> int:
    base = src / "bala" if (src / "bala").is_dir() else src
    dest.mkdir(parents=True, exist_ok=True)
    bad = 0
    for part in sorted(base.glob("[0-9][0-9][0-9][0-9]-*.csv")):
        target = dest / part.name
        target.write_bytes(part.read_bytes())
        bad += _report(part.name, target, say)
    return bad


def _report(name: str, path: Path, say) -> int:
    try:
        rec = parse_file(path)
    except RecordingError as exc:
        say(f"{name}: unreadable ({exc})")
        return 1
    why = verdict(rec)
    if why:
        say(f"{name}: {why}")
        return 1
    tail = f"{rec.footer_rows} rows, {rec.footer_drops} drops" if rec.footer_rows is not None else "continues"
    say(f"{name}: ok ({tail})")
    return 0


# --- analyse ---------------------------------------------------------------------------

def percentile(values, p: float):
    """Nearest rank."""
    ordered = sorted(values)
    if not ordered:
        return None
    return ordered[max(0, math.ceil(p * len(ordered)) - 1)]


def segments(rows) -> list[list[dict]]:
    out, cur = [], []
    for row in rows:
        if row["mode"] == "RUN":
            cur.append(row)
        elif cur:
            out.append(cur)
            cur = []
    if cur:
        out.append(cur)
    return out


def swings(values, times, threshold):
    """Zigzag extrema of `values` with at least `threshold` between neighbours: (time, value)."""
    ext = []
    if not values:
        return ext
    hi = lo = (times[0], values[0])
    direction = 0
    for t, v in zip(times, values):
        if v > hi[1]:
            hi = (t, v)
        if v < lo[1]:
            lo = (t, v)
        if direction >= 0 and hi[1] - v >= threshold and hi[1] - lo[1] >= threshold:
            ext.append(hi)
            direction = -1
            lo = (t, v)
            hi = (t, v)
        elif direction <= 0 and v - lo[1] >= threshold and hi[1] - lo[1] >= threshold:
            ext.append(lo)
            direction = 1
            hi = (t, v)
            lo = (t, v)
    if ext and ext[0][0] == times[0]:
        ext.pop(0)
    return ext


def oscillation(rows):
    """(frequency in Hz, growth per cycle), None where the segment does not swing."""
    lean = [r["lean_cdeg"] / 100.0 for r in rows]
    times = [r["t_ms"] / 1000.0 for r in rows]
    ext = swings(lean, times, SWING_MIN_DEG)
    if len(ext) < 3:
        return None, None
    span = ext[-1][0] - ext[0][0]
    freq = (len(ext) - 1) / 2.0 / span if span > 0 else None
    amps = [abs(ext[i + 1][1] - ext[i][1]) for i in range(len(ext) - 1)]
    ratios = [amps[i + 2] / amps[i] for i in range(len(amps) - 2) if amps[i] > 0]
    if not ratios:
        return freq, None
    return freq, math.exp(sum(math.log(r) for r in ratios if r > 0) / len(ratios))


def balance_lean(rows):
    calm = [r["lean_cdeg"] / 100.0 for r in rows
            if abs(r["vel_mmps"]) <= SMALL_SPEED_MMPS and abs(r["cmd_speed"]) <= SMALL_CMD
            and abs(r["cmd_turn"]) <= SMALL_CMD]
    return sum(calm) / len(calm) if calm else None


def saturation(rows):
    if not rows:
        return None
    hot = sum(1 for r in rows if max(abs(r["c_l"]), abs(r["c_r"])) >= SATURATED)
    return hot / len(rows)


def jitter(rows, rate_hz):
    dts = [r["dt_us"] for r in rows if r["dt_us"] > 0]
    period = 1e6 / rate_hz
    return {"p50": percentile(dts, 0.50), "p99": percentile(dts, 0.99), "max": max(dts) if dts else None,
            "overruns": sum(1 for d in dts if d > 1.5 * period)}


def delay_s(rows):
    """The lag of the strongest correlation between the command and the lean acceleration."""
    if len(rows) < 20:
        return None
    dt = (rows[-1]["t_ms"] - rows[0]["t_ms"]) / 1000.0 / (len(rows) - 1)
    if dt <= 0:
        return None
    cmd = [(r["c_l"] + r["c_r"]) / 2000.0 for r in rows]
    acc = [(rows[i + 1]["rate_cdps"] - rows[i]["rate_cdps"]) / 100.0 / dt for i in range(len(rows) - 1)]
    cmd = cmd[:len(acc)]
    best, best_lag = 0.0, None
    for lag in range(0, int(LAG_MAX_S / dt) + 1):
        a, b = cmd[:len(cmd) - lag], acc[lag:]
        n = len(a)
        if n < 10:
            break
        ma, mb = sum(a) / n, sum(b) / n
        num = sum((x - ma) * (y - mb) for x, y in zip(a, b))
        den = math.sqrt(sum((x - ma) ** 2 for x in a) * sum((y - mb) ** 2 for y in b))
        if den == 0:
            continue
        corr = abs(num / den)
        if corr > best:
            best, best_lag = corr, lag
    return None if best_lag is None else best_lag * dt


def metrics(rows, rate_hz, run=None):
    run = rows if run is None else run
    freq, growth = oscillation(run)
    return {"rows": len(rows), "run_rows": len(run), "freq_hz": freq, "growth": growth,
            "balance_lean_deg": balance_lean(run), "saturation": saturation(run),
            "dt": jitter(rows, rate_hz), "delay_s": delay_s(run)}


def analyse(rec: Recording) -> dict:
    segs = segments(rec.rows)
    return {"segments": [metrics(s, rec.rate_hz) for s in segs],
            "whole": metrics(rec.rows, rec.rate_hz, [r for s in segs for r in s]), "starts_ms": [s[0]["t_ms"] for s in segs]}


def _fmt(value, spec="{:.3f}"):
    return "n/a" if value is None else spec.format(value)


def format_metrics(m: dict, title: str) -> str:
    dt = m["dt"]
    return (f"{title}: {m['run_rows']} RUN rows of {m['rows']}\n"
            f"  oscillation {_fmt(m['freq_hz'], '{:.2f}')} Hz, growth {_fmt(m['growth'])} per cycle\n"
            f"  balance lean {_fmt(m['balance_lean_deg'], '{:.2f}')} deg\n"
            f"  saturation {_fmt(None if m['saturation'] is None else m['saturation'] * 100, '{:.1f}')} %\n"
            f"  dt p50 {dt['p50']} us, p99 {dt['p99']} us, max {dt['max']} us, overruns {dt['overruns']}\n"
            f"  delay {_fmt(None if m['delay_s'] is None else m['delay_s'] * 1000, '{:.0f}')} ms\n")


def load_recordings(path: Path) -> Recording:
    """A file, or a directory of parts joined in order into one recording."""
    if path.is_file():
        return parse_file(path)
    parts = sorted(path.glob("[0-9][0-9][0-9][0-9]-*.csv"))
    if not parts:
        raise RecordingError(f"no recording under {path}")
    first = parse_file(parts[0])
    for part in parts[1:]:
        nxt = parse_file(part)
        first.rows.extend(nxt.rows)
        first.footer_rows, first.footer_drops, first.cont = nxt.footer_rows, nxt.footer_drops, nxt.cont
    return first


def draw_png(rec: Recording, path: Path, size=DEFAULT_PNG_SIZE) -> None:
    from PIL import Image, ImageDraw
    width, height = size
    img = Image.new("RGB", (width, height), "white")
    d = ImageDraw.Draw(img)
    rows = rec.rows
    if len(rows) >= 2:
        t0, t1 = rows[0]["t_ms"], rows[-1]["t_ms"]
        span = max(1, t1 - t0)
        panels = (("lean", lambda r: r["lean_cdeg"] / 100.0, "blue"),
                  ("command", lambda r: (r["c_l"] + r["c_r"]) / 2000.0, "green"),
                  ("gain", lambda r: float(r["gain_pct"]), "red"))
        band = height // len(panels)
        for i, (name, get, colour) in enumerate(panels):
            vals = [get(r) for r in rows]
            lo, hi = min(vals), max(vals)
            if hi == lo:
                hi = lo + 1.0
            y0 = i * band + 10
            y1 = (i + 1) * band - 10
            pts = [((r["t_ms"] - t0) * (width - 1) / span, y1 - (v - lo) * (y1 - y0) / (hi - lo))
                   for r, v in zip(rows, vals)]
            d.line(pts, fill=colour, width=1)
            d.text((4, y0), name, fill="black")
        for start in analyse(rec)["starts_ms"]:
            x = (start - t0) * (width - 1) / span
            d.line([(x, 0), (x, height - 1)], fill="gray", width=1)
    img.save(path, "PNG")


# --- listen ----------------------------------------------------------------------------

LIVE_NODE = "/dev/livepipe"
GAP = re.compile(r"^# gap (\d+)$")
SHOW_EVERY = 50


def next_live_path(dest: Path) -> Path:
    n = 0
    while (dest / f"live-{n:04d}.csv").exists():
        n += 1
    return dest / f"live-{n:04d}.csv"


def listen(transport, dest: Path, stop, say=print, command: str = f"cat {LIVE_NODE}") -> Path:
    """One long read of the live node, written in the recording format: the `#` header and column
    lines as they come, every well-formed row, then `# end rows=<n> drops=<n>` (the drops are what the
    node reported as gaps). Returns the file."""
    dest.mkdir(parents=True, exist_ok=True)
    path = next_live_path(dest)
    state = {"rows": 0, "drops": 0, "lines": []}
    names = list(COLUMNS)

    def on_line(line: str) -> None:
        line = line.strip()
        if line.startswith("#"):
            m = GAP.match(line)
            if m:
                state["drops"] += int(m.group(1))
            elif not FOOTER.match(line) and line != "# cont":
                state["lines"].append(line)
            return
        fields = line.split(",")
        if line.startswith("t_ms"):
            state["lines"].append(line)
            return
        if len(fields) != len(names) or not fields[0].isdigit():
            return
        state["lines"].append(line)
        state["rows"] += 1
        if state["rows"] % SHOW_EVERY == 0:
            row = dict(zip(names, fields))
            say(f"{row['t_ms']} ms {row['mode']} lean {int(row['lean_cdeg']) / 100:.2f} deg "
                f"cmd {int(row['c_l']) / 1000:.2f} gain {row['gain_pct']} % dt {row['dt_us']} us")

    try:
        transport.stream(command, on_line, stop)
    finally:
        state["lines"].append(f"# end rows={state['rows']} drops={state['drops']}")
        path.write_text("\n".join(state["lines"]) + "\n", encoding="utf-8")
    say(f"{path}: {state['rows']} rows, {state['drops']} drops")
    return path


# --- the commands ----------------------------------------------------------------------

def open_transport(args):
    """The serial shell of the board as `run(command) -> (output, status)`."""
    from . import shell as S
    seams = S.make_seams()
    session = S._session(args, seams)

    class Transport:
        def __enter__(self):
            session.__enter__()
            session.open()
            return self

        def __exit__(self, *exc):
            return session.__exit__(*exc)

        def run(self, command, timeout=120.0):
            res = session.run(command, timeout)
            return res.output, res.status

        def stream(self, command, on_line, stop):
            session.stream(command, on_line, stop)

    return Transport()


def cmd_pull(args) -> None:
    dest = Path(args.out)
    try:
        if args.src:
            bad = pull_from(Path(args.src), dest)
        else:
            with open_transport(args) as transport:
                bad = pull(transport, dest)
    except (RecordingError, OSError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    sys.exit(1 if bad else 0)


def cmd_analyse(args) -> None:
    try:
        rec = load_recordings(Path(args.path))
    except (RecordingError, OSError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    result = analyse(rec)
    for i, seg in enumerate(result["segments"]):
        sys.stdout.write(format_metrics(seg, f"RUN segment {i + 1} (from {result['starts_ms'][i]} ms)"))
    sys.stdout.write(format_metrics(result["whole"], "whole run"))
    if args.png:
        draw_png(rec, Path(args.png), (args.width, args.height))


def cmd_listen(args) -> None:
    import threading
    halt = threading.Event()
    try:
        with open_transport(args) as transport:
            try:
                listen(transport, Path(args.out), lambda: halt.is_set())
            except KeyboardInterrupt:
                halt.set()
    except (RecordingError, OSError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    sys.exit(0)
