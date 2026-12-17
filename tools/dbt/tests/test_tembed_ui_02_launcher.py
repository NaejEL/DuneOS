"""TEMBED-UI-02 — what the launcher presents and what it logs while you navigate.

Reads `launcher.c` and the docs from the git index (LEG-38); every counter-example
that proves a check can fail is built under tmp_path.

  - a status-bar repaint in the idle tick is presented as a rectangle (AC10), and
    no navigation path pushes the whole frame (AC3);
  - nothing the launcher logs per frame, per input event or once per run reaches
    the flash `/log` backend at INFO or DEBUG (AC12);
  - the frame log has the documented fields (AC14).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

LAUNCHER = "apps/user/launcher/launcher.c"
PSRAM_DOC = "docs/dev/psram-app-exec.md"

PER_FRAME_FUNCTIONS = (
    "frame_done", "render_home", "present", "poll_top", "wallpaper_bg",
    "launcher_icon", "category_icon", "icon_lookup", "launcher_pixels",
    "files_opened", "sync_view", "warm_step",
)
NAVIGATION_FUNCTIONS = ("render_home", "present", "poll_top")

FRAME_LOG_FORMAT = ("frame: screen=%s n=%lu avg_us=%lu max_us=%lu flush_px=%lu "
                    "sd_opens=%lu intents=%lu")
FRAME_LOG_PARTS = ("bg_us=%lu bar_us=%lu icon_us=%lu "
                   "flush_us=%lu drain_us=%lu")
FRAME_LOG_PARTS_DOC = ("bg_us=<wallpaper restore> bar_us=<top and bottom bar> "
                       "icon_us=<icons and label> flush_us=<panel flush> "
                       "drain_us=<input drain>")
FRAME_LOG_DOC = ("frame: screen=<cats|apps> n=<N> avg_us=<a> max_us=<b> "
                 "flush_px=<avg flushed pixels> sd_opens=<files opened during frames> "
                 "intents=<k>")

_BLOCK_COMMENTS = re.compile(r"/\*.*?\*/", re.S)
_LINE_COMMENTS = re.compile(r"//[^\n]*")
_STRINGS = re.compile(r'"(?:\\.|[^"\\])*"')
_PLAIN_LOG = re.compile(r"\b(?:DLOG[EWID]|dlog)\s*\(")
_PLAIN_INFO_OR_DEBUG = re.compile(
    r"\b(?:DLOGI|DLOGD)\s*\(|\bdlog\s*\(\s*DLOG_(?:INFO|DEBUG)\b")


def _tracked_text(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _code(text: str) -> str:
    """Source with comments and string literals blanked: what is left is code."""
    text = _LINE_COMMENTS.sub("", _BLOCK_COMMENTS.sub("", text))
    return _STRINGS.sub('""', text)


def _body(code: str, name: str) -> str | None:
    """The text between the braces of the function `name` defined in `code`."""
    head = re.search(r"^[A-Za-z_][^;\n]*?\b" + re.escape(name) + r"\s*\([^;{]*?\)\s*\{",
                     code, re.M)
    if head is None:
        return None
    depth, i = 1, head.end()
    while i < len(code) and depth:
        depth += {"{": 1, "}": -1}.get(code[i], 0)
        i += 1
    return code[head.end():i - 1]


def unpresented_polls(code: str) -> list[int]:
    """Offsets of every `ui_statusbar_top_poll()` whose repaint is not followed, in
    the same function, by a rectangle flush: on /dev/fb0 the bar reaches the panel
    only then."""
    bad = []
    for m in re.finditer(r"\bui_statusbar_top_poll\s*\(", code):
        if not re.search(r"\bif\s*\(\s*!?\s*$", code[max(0, m.start() - 40):m.start()]):
            bad.append(m.start())
            continue
        rest = code[m.end():]
        end = rest.find("\n}\n")
        body = rest if end < 0 else rest[:end]
        if not re.search(r"\b(?:present|ui_flush_rect)\s*\(", body):
            bad.append(m.start())
    return bad


def noisy_logging(code: str) -> list[str]:
    """What reaches /log that must not: INFO or DEBUG anywhere, and any plain
    dlog at all inside a function that runs once per frame."""
    bad = [m.group(0) for m in _PLAIN_INFO_OR_DEBUG.finditer(code)]
    for name in PER_FRAME_FUNCTIONS:
        body = _body(code, name)
        if body is not None:
            bad += [f"{name}: {m.group(0)}" for m in _PLAIN_LOG.finditer(body)]
    return bad


def whole_frame_flushes(code: str) -> list[str]:
    bad = []
    for name in NAVIGATION_FUNCTIONS:
        body = _body(code, name) or ""
        bad += [f"{name}: {m.group(0)}" for m in re.finditer(r"\b(?:ui_flush|gfx_flush)\s*\(", body)]
    return bad


def test_the_idle_tick_presents_the_top_bar_it_repainted():
    code = _code(_tracked_text(LAUNCHER))
    assert unpresented_polls(code) == []
    assert "ui_statusbar_top_poll" in code
    assert "ui_flush_rect(" in (_body(code, "present") or "")


def test_a_poll_that_repaints_and_never_presents_is_caught(tmp_path):
    bad = tmp_path / "launcher.c"
    bad.write_text(
        "static void idle(ui_t *ui) {\n"
        "    ui_statusbar_top_poll(ui, \"x\");\n"
        "}\n"
        "static void idle2(ui_t *ui) {\n"
        "    if (ui_statusbar_top_poll(ui, \"x\")) return;\n"
        "    other(ui);\n"
        "}\n")
    assert len(unpresented_polls(_code(bad.read_text()))) == 2
    good = ("static void idle(ui_t *ui) {\n"
            "    if (!ui_statusbar_top_poll(ui, \"x\")) return;\n"
            "    present(ui, 1);\n"
            "}\n")
    assert unpresented_polls(_code(good)) == []


def test_no_navigation_path_pushes_the_whole_frame():
    assert whole_frame_flushes(_code(_tracked_text(LAUNCHER))) == []
    assert whole_frame_flushes(_code(
        "static void render_home(ui_t *ui) {\n    ui_flush(ui);\n}\n")) == [
            "render_home: ui_flush("]


def test_the_launcher_logs_nothing_per_frame_to_the_flash_log():
    code = _code(_tracked_text(LAUNCHER))
    assert noisy_logging(code) == []
    for name in PER_FRAME_FUNCTIONS:
        assert _body(code, name) is not None, f"{name} is not defined in launcher.c"


def test_a_per_frame_log_on_the_flash_backend_is_caught(tmp_path):
    bad = tmp_path / "launcher.c"
    bad.write_text(
        "static void frame_done(int screen) {\n"
        "    DLOGI(\"frame: n=%d\", screen);\n"
        "}\n"
        "static void render_home(ui_t *ui) {\n"
        "    DLOGW(\"slow\");\n"
        "}\n"
        "void app_main(void) {\n"
        "    dlog(DLOG_INFO, \"launching\");\n"
        "}\n")
    found = noisy_logging(_code(bad.read_text()))
    assert "DLOGI(" in found and "frame_done: DLOGI(" in found
    assert "render_home: DLOGW(" in found
    assert any(f.startswith("dlog(") for f in found)
    sd_only = ("static void frame_done(int screen) {\n"
               "    DLOGI_SD(\"frame: n=%d\", screen);\n"
               "    dlog_sd(DLOG_WARN, \"slow\");\n"
               "}\n")
    assert noisy_logging(_code(sd_only)) == []


def _joined_literals(text: str) -> str:
    return re.sub(r'"\s*\n\s*"', "", text)


def test_the_frame_log_carries_the_documented_fields():
    assert FRAME_LOG_FORMAT in _joined_literals(_tracked_text(LAUNCHER))
    assert FRAME_LOG_PARTS in _joined_literals(_tracked_text(LAUNCHER))
    doc = _tracked_text(PSRAM_DOC)
    assert FRAME_LOG_DOC in doc
    assert FRAME_LOG_PARTS_DOC in doc
    assert "icon_avg_us" not in doc
