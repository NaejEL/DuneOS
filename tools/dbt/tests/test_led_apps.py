"""LED-01 AC25, AC26, AC29 — the two apps' manifests and sources, and the licensing rule."""

import re
import subprocess
from pathlib import Path

import yaml

from dbt.tests.profile_index import expand_doc

REPO_ROOT = Path(__file__).resolve().parents[3]
APPS = REPO_ROOT / "apps" / "user"

PERM_GPIO, PERM_SPI, PERM_FS_READ, PERM_INPUT, PERM_FB = 1, 4, 32, 256, 512


def _manifest(name):
    return yaml.safe_load((APPS / name / "duneos.yaml").read_text())


def test_leds_manifest():
    m = _manifest("leds")
    assert m["heap_size"] > 0
    assert m["permissions"] & (PERM_GPIO | PERM_SPI | PERM_INPUT | PERM_FB) == \
        PERM_GPIO | PERM_SPI | PERM_INPUT | PERM_FB
    assert m["requires"] == {"ledstrip": True}
    assert m["capabilities"] == ["display", "ledstrip"]
    sources = set(m["sources"])
    assert "$ROOT/lib/ledfx/led_fx.c" in sources and "$SDK/led/led_strip.c" in sources
    assert any(s.startswith("$SDK/ui/") for s in sources)
    assert "$SDK/display/gfx.c" in sources
    assert any(s.startswith("$SDK/input/") for s in sources)


def test_ledbench_manifest():
    m = _manifest("ledbench")
    assert m["permissions"] == PERM_GPIO | PERM_FS_READ | PERM_INPUT
    assert m["requires"] == {"ledstrip": True}
    assert "ledstrip" in m["capabilities"]


def test_the_apps_use_intents_and_take_the_count_from_the_node():
    leds = (APPS / "leds" / "leds.c").read_text()
    assert "KEY_" not in leds and "INPUT_INTENT_" in leds
    assert "info.count" in leds
    for name in ("leds", "ledbench"):
        text = (APPS / name / f"{name}.c").read_text()
        assert not re.search(r"\b(SIZE|COUNT)\s*=\s*\d+", text)


def test_the_leds_icon_is_a_single_mdi_glyph():
    svg = (APPS / "leds" / "icon.svg").read_text()
    assert svg.count("<path") == 1 and 'viewBox="0 0 24 24"' in svg


def test_ledbench_prints_every_line_the_board_script_expects():
    src = (APPS / "ledbench" / "ledbench.c").read_text()
    for needle in ("ledstrip frames=", "ledstrip capped frames=", "ledstrip cap scale=",
                   "ledstrip busy errno=", "rmt %s rc=", "bench %s ns_per_px=",
                   "bench fx %s ns_per_px="):
        assert needle in src, needle
    for name in ("led_scale8", "led_blend_rgb8", "led_blend_rgb16", "led_blend_oklab",
                 "led_hsv8_to_rgb8_rainbow", "led_hsv16_to_rgb16", "led_palette16_get",
                 "led_palette16_get16", "led_noise8_2d", "led_output", "led_blur1d"):
        assert f'"{name}"' in src, name


def test_both_apps_ship_in_the_two_full_profiles():
    for profile in ("cardputer-full", "t-embed-full"):
        apps_sd = expand_doc(yaml.safe_load(
            (REPO_ROOT / "profiles" / profile / "profile.yaml").read_text()))["apps_sd"]
        assert "leds" in apps_sd and "ledbench" in apps_sd


def test_the_board_script_is_the_one_the_spec_names():
    script = yaml.safe_load((REPO_ROOT / "tests" / "board" / "ledstrip.yaml").read_text())
    commands = [s.get("command") for s in script["steps"] if s["kind"] == "run"]
    for needle in ("ls /dev", "run ledbench frames 200", "run ledbench capped 120", "run ledbench cap",
                   "run ledbench busy", "run ledbench rmt", "run ledbench math"):
        assert needle in commands
    assert commands.count("run ledbench frames 10") == 20
    assert commands.count("free") == 2


def test_the_doc_snippet_is_the_one_the_host_test_compiles():
    doc = (REPO_ROOT / "sdk" / "led" / "README.md").read_text()
    section = doc.split("## A status LED in a few lines", 1)[1]
    block = re.search(r"```c\n(.*?)```", section, flags=re.S).group(1)
    assert block == (REPO_ROOT / "tests" / "host" / "led_snippet.inc").read_text()
    assert len([ln for ln in block.splitlines() if not ln.startswith("#include")]) <= 15


def test_the_doc_sits_beside_the_code_and_names_the_board_keys():
    assert (REPO_ROOT / "sdk" / "led" / "README.md").is_file()
    assert (REPO_ROOT / "apps" / "user" / "leds" / "README.md").is_file()
    board_doc = (REPO_ROOT / "docs" / "dev" / "adding-a-board.md").read_text()
    for key in ("sk6812", "max_brightness", "max_ma", "order"):
        assert key in board_doc
    assert (REPO_ROOT / "lib" / "ledfx" / "NOTICE.md").is_file()


def test_no_wled_outside_the_licensing_lines():
    tracked = subprocess.run(
        ["git", "ls-files", "sdk/led", "lib/ledfx", "apps/user/leds", "apps/user/ledbench"],
        cwd=REPO_ROOT, check=True, capture_output=True, text=True).stdout.split()
    assert tracked
    for rel in tracked:
        path = REPO_ROOT / rel
        if path.name == "NOTICE.md" or not path.is_file():
            continue
        assert "wled" not in path.read_text(errors="ignore").lower(), rel
