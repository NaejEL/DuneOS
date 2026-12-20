"""BALA-02 AC3: the drive-remote page is a shipped file, loads nothing from outside, stops the
robot on every way a hand can leave it, reads its token from its own URL and never stores it.
Read from the git index (LEG-38)."""

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
PAGE = "sdk/net/www/drive_remote.html"
APP = "apps/user/bala"


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True, check=True,
                          text=True).stdout


def page():
    return _git("show", f":{PAGE}")


@pytest.mark.parametrize("needle", ["<script src", "<link", "<img", "http://", "https://"])
def test_the_page_loads_nothing_from_outside(needle):
    assert needle not in page().lower()


@pytest.mark.parametrize("store", ["localStorage", "sessionStorage", "document.cookie", "indexedDB"])
def test_the_page_never_stores_the_token(store):
    assert store not in page()


def test_the_token_is_read_from_the_pages_own_url():
    assert re.search(r"new URLSearchParams\(location\.search\)\.get\(\"k\"\)", page())


def _function_body(text, name):
    m = re.search(rf"function {name}\(\)\s*\{{(.*?)\n  \}}", text, re.S)
    assert m, f"no function {name}"
    return m.group(1)


def test_releasing_sends_a_zero_command():
    text = page()
    assert re.search(r'query\(0,\s*0\)', _function_body(text, "sendZero"))
    assert "sendZero()" in _function_body(text, "release")


@pytest.mark.parametrize("target,event", [
    ("pad", "pointerup"), ("pad", "pointercancel"), ("window", "blur"),
    ("document", "visibilitychange"), ("window", "pagehide"),
])
def test_every_way_of_letting_go_ends_in_release(target, event):
    text = page()
    m = re.search(rf'{target}\.addEventListener\("{event}",\s*([^;]*?)\);', text, re.S)
    assert m, f"no {event} handler"
    handler = m.group(1)
    assert "release" in handler


def test_bala_resolves_the_page_with_the_share_path_and_embeds_none_of_it():
    assert "DUNEOS_SHARE_PATH" in _git("show", f":{APP}/bala_remote_net.c")
    assert "$SDK/net/www/drive_remote.html" in _git("show", f":{APP}/duneos.yaml")
    for path in _git("ls-files", "sdk", APP).splitlines():
        if path.endswith(".c"):
            assert "<html" not in _git("show", f":{path}").lower(), path
