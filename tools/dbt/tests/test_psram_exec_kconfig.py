"""PSRAM-EXEC-01 — the opt-in switch stays opt-in (AC1, AC2, AC3).

The symbol, its overlay and the CMake hook are read from tracked files; the
bspgen output for the T-Embed is regenerated into tmp_path (`regenerated_root`).
No gitignored artefact is read.
"""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SYMBOL = "CONFIG_DUNEOS_PSRAM_APP_EXEC"
KCONFIG = REPO_ROOT / "kernel" / "duneos_loader" / "Kconfig"
OVERLAY = REPO_ROOT / "sdkconfig.psram-exec"
CMAKE = REPO_ROOT / "CMakeLists.txt"


def _symbol_block() -> list[str]:
    lines = KCONFIG.read_text(encoding="utf-8").splitlines()
    start = next(i for i, ln in enumerate(lines)
                 if ln.strip() == "config DUNEOS_PSRAM_APP_EXEC")
    block = []
    for ln in lines[start + 1:]:
        if re.match(r"\s*(config|endmenu|menu|choice)\b", ln):
            break
        block.append(ln.strip())
    return block


def test_symbol_is_a_bool_defaulting_to_n():
    block = _symbol_block()
    assert any(ln.startswith("bool") for ln in block)
    assert "default n" in block
    assert not any(ln.startswith("default") and ln != "default n" for ln in block)


def test_symbol_depends_on_spiram_s3_and_real_silicon():
    deps = next(ln for ln in _symbol_block() if ln.startswith("depends on"))
    terms = {t.strip() for t in deps[len("depends on"):].split("&&")}
    assert {"SPIRAM", "IDF_TARGET_ESP32S3", "!DUNEOS_TARGET_QEMU"} <= terms


def _sets_it(text: str) -> bool:
    return any(ln.strip() == f"{SYMBOL}=y" for ln in text.splitlines())


def test_no_tracked_default_turns_it_on():
    offenders = [REPO_ROOT / "sdkconfig.defaults", CMAKE]
    offenders += sorted((REPO_ROOT / "boards").glob("*/board.yaml"))
    offenders += sorted((REPO_ROOT / "profiles").glob("*/profile.yaml"))
    assert len(offenders) > 10
    for p in offenders:
        assert not _sets_it(p.read_text(encoding="utf-8")), p
        assert f"{SYMBOL}=y" not in p.read_text(encoding="utf-8"), p


def test_regenerated_tembed_fragment_leaves_it_off(regenerated_root):
    frag = regenerated_root / "boards" / "lilygo-t-embed-cc1101" / "sdkconfig.board"
    text = frag.read_text(encoding="utf-8")
    assert "CONFIG_SPIRAM=y" in text
    assert SYMBOL not in text


def test_overlay_has_exactly_the_one_setting():
    active = [ln.strip() for ln in OVERLAY.read_text(encoding="utf-8").splitlines()
              if ln.strip() and not ln.strip().startswith("#")]
    assert active == [f"{SYMBOL}=y"]


def test_cmake_appends_the_overlay_only_under_the_env_var_after_the_board_fragment():
    text = CMAKE.read_text(encoding="utf-8")
    m = re.search(r'if\(NOT "\$ENV\{DUNEOS_PSRAM_EXEC\}" STREQUAL ""'
                  r' AND NOT "\$ENV\{DUNEOS_PSRAM_EXEC\}" STREQUAL "0"\)\s*'
                  r'list\(APPEND SDKCONFIG_DEFAULTS "sdkconfig.psram-exec"\)\s*endif\(\)',
                  text)
    assert m, "the overlay must be appended under an env-gated if()"
    assert text.index("boards/${DUNEOS_BOARD}/sdkconfig.board") < m.start()
    assert text.count("sdkconfig.psram-exec") == 1
