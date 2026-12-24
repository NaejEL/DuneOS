"""BENCH-FIX-01 — `ui_action_menu_intent()` returns UI_ACTION_MENU_MOVED when the
highlight moves and the caller must repaint. Settings dropped it for every menu of
two entries or more. Every app file that feeds the menu must handle MOVED (directly
or through Settings' `sm_menu_feed`) or be listed here with a reason.

Reads tracked content from the git index only."""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

REDRAWS_AFTER_EVERY_INTENT = {
    "apps/system/bin/edit/edit.c": "edit repaints after every intent it reads",
}

HANDLERS = ("UI_ACTION_MENU_MOVED", "sm_menu_feed(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def offenders(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in sorted(files.items()):
        code = _strip_comments(text)
        if "ui_action_menu_intent(" not in code:
            continue
        if path in REDRAWS_AFTER_EVERY_INTENT:
            continue
        if not any(h in code for h in HANDLERS):
            bad.append(path)
    return bad


def _tracked_apps() -> dict[str, str]:
    out = {}
    for p in _git("ls-files", "--", "apps").splitlines():
        if p.endswith((".c", ".h")):
            out[p] = _git("show", f":{p}")
    return out


def test_every_menu_user_repaints_on_moved():
    assert offenders(_tracked_apps()) == []


def test_the_scan_sees_the_known_users():
    users = {p for p, t in _tracked_apps().items()
             if "ui_action_menu_intent(" in _strip_comments(t)}
    assert "apps/user/settings/settings.c" in users
    assert "apps/user/wifi/wifi.c" in users
    assert "apps/system/bin/edit/edit.c" in users


def test_a_user_that_drops_moved_is_caught(tmp_path):
    bad = "static void f(void){ int r = ui_action_menu_intent(&m, it); if (r == UI_ACTION_MENU_CANCEL) return; }"
    good = "static void f(void){ int r = ui_action_menu_intent(&m, it); if (r == UI_ACTION_MENU_MOVED) draw(); }"
    comment_only = "/* see ui_action_menu_intent( */"
    files = {"apps/user/bad.c": bad, "apps/user/good.c": good,
             "apps/user/doc.h": comment_only,
             "apps/system/bin/edit/edit.c": bad}
    assert offenders(files) == ["apps/user/bad.c"]


def _function_body(code: str, signature: str) -> str:
    start = code.index(signature)
    open_at = code.index("{", start)
    depth = 0
    for i in range(open_at, len(code)):
        depth += code[i] == "{"
        depth -= code[i] == "}"
        if depth == 0:
            return code[open_at:i + 1]
    raise AssertionError(signature)


def settings_repaints_the_menu(code: str) -> bool:
    """draw_all() paints through draw_screen(), whose last branch (MODE_MENU) calls
    draw_menu(), which paints the menu."""
    code = _strip_comments(code)
    draw_all = _function_body(code, "static void draw_all(")
    screen = _function_body(code, "static void draw_screen(")
    menu = _function_body(code, "static void draw_menu(")
    tail = screen[screen.rindex("else {"):]
    return ("draw_screen" in draw_all and "draw_menu(a)" in tail
            and "ui_action_menu_draw(" in menu)


def test_settings_draw_all_repaints_the_menu():
    assert settings_repaints_the_menu(_git("show", ":apps/user/settings/settings.c"))


def test_a_settings_that_stops_painting_the_menu_is_caught():
    broken = """
static void draw_menu(app_t *a) { hint(a, "ok", "cancel"); }
static void draw_screen(gfx_ctx_t *g, void *user) { if (x) { f(); } else { draw_menu(a); } }
static void draw_all(app_t *a) { gfx_frame(a->g, draw_screen, a); }
"""
    assert not settings_repaints_the_menu(broken)
    assert settings_repaints_the_menu(broken.replace(
        'hint(a, "ok", "cancel");', 'ui_action_menu_draw(a->ui, &a->menu);'))
